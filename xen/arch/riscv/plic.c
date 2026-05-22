/* SPDX-License-Identifier: GPL-2.0-only */

#include <xen/bug.h>
#include <xen/cpu.h>
#include <xen/device_tree.h>
#include <xen/errno.h>
#include <xen/init.h>
#include <xen/irq.h>
#include <xen/mm.h>
#include <xen/notifier.h>
#include <xen/percpu.h>
#include <xen/spinlock.h>
#include <xen/vmap.h>
#include <xen/xvmalloc.h>

#include <asm/intc.h>
#include <asm/io.h>
#include <asm/plic.h>
#include <asm/riscv_encoding.h>

struct plic_context {
    void __iomem *reg_base;
    spinlock_t reg_enable_lock;
    void __iomem *reg_enable_base;
};

struct plic_hw {
    cpumask_t lmask;
    void __iomem *reg_priority_base;
};

static struct plic_context *plic_claim_cntx[PLIC_MAX_DEVICES];

static struct plic_hw plic_priv;

static struct plic_context *plic_cpu_context[NR_CPUS];

static struct intc_info __ro_after_init plic_info = {
    .hw_variant = INTC_PLIC,
};

static void cf_check plic_context_enable_irq(struct plic_context *cntx,
                                             unsigned int hwirq)
{
    void __iomem *reg;
    uint32_t bit;
    unsigned long flags;

    reg = cntx->reg_enable_base + (PLIC_IRQ_WORD(hwirq) << PLIC_WORD_SHIFT);
    bit = PLIC_IRQ_MASK(hwirq);

    spin_lock_irqsave(&cntx->reg_enable_lock, flags);
    writel(readl(reg) | bit, reg);
    spin_unlock_irqrestore(&cntx->reg_enable_lock, flags);
}

static void cf_check plic_context_disable_irq(struct plic_context *cntx,
                                              unsigned int hwirq)
{
    void __iomem *reg;
    uint32_t mask;
    unsigned long flags;

    reg = cntx->reg_enable_base + (PLIC_IRQ_WORD(hwirq) << PLIC_WORD_SHIFT);
    mask = ~PLIC_IRQ_MASK(hwirq);

    spin_lock_irqsave(&cntx->reg_enable_lock, flags);
    writel(readl(reg) & mask, reg);
    spin_unlock_irqrestore(&cntx->reg_enable_lock, flags);
}

static int cf_check plic_irq_enable_with_mask(irq_desc_t *d,
                                              const cpumask_t *mask)
{
    int cpu;
    cpumask_t amask;
    struct plic_context *cntx;
    struct plic_hw *hw = &plic_priv;

    cpumask_and(&amask, mask, &hw->lmask);
    cpumask_and(&amask, &amask, &cpu_online_map);
    cpu = cpumask_any(&amask);
    if ( cpu >= nr_cpu_ids )
        return -EINVAL;

    cntx = plic_cpu_context[cpu];
    ASSERT(cntx);

    clear_bit(_IRQ_DISABLED, &d->status);

    writel(1, hw->reg_priority_base + d->irq * PRIORITY_PER_ID);
    plic_context_enable_irq(cntx, d->irq);

    return 0;
}

static void cf_check plic_irq_enable(irq_desc_t *d)
{
    plic_irq_enable_with_mask(d, d->affinity);
}

static void cf_check plic_irq_disable(irq_desc_t *d)
{
    int cpu;
    struct plic_hw *hw = &plic_priv;

    writel(0, hw->reg_priority_base + d->irq * PRIORITY_PER_ID);
    for_each_cpu ( cpu, &hw->lmask )
        plic_context_disable_irq(plic_cpu_context[cpu], d->irq);

    set_bit(_IRQ_DISABLED, &d->status);
}

static void cf_check plic_irq_set_affinity(irq_desc_t *d, const cpumask_t *mask)
{
    plic_irq_disable(d);
    plic_irq_enable_with_mask(d, mask);
}

static inline void plic_context_init(struct plic_context *cntx)
{
    /* HWIRQ prio must be > this to trigger an interrupt */
    writel(0, cntx->reg_base + CONTEXT_THRESHOLD);
}

static int plic_cpu_init(unsigned int cpu)
{
    struct plic_context *cntx = plic_cpu_context[cpu];

    if ( !cntx )
    {
        printk(XENLOG_ERR "PLIC: no S-mode context for CPU%u\n", cpu);

        return -EINVAL;
    }

    plic_context_init(cntx);

    return 0;
}

static int cf_check cpu_callback(struct notifier_block *nfb, unsigned long action,
                        void *hcpu)
{
    unsigned int cpu = (unsigned long)hcpu;
    int rc = 0;

    switch ( action )
    {
    case CPU_UP_PREPARE:
        if ( (rc = plic_cpu_init(cpu)) )
            printk(XENLOG_ERR "PLIC: failed to init CPU%u context\n", cpu);

        break;

    case CPU_STARTING:
        /*
         * OpenSBI's secondary-hart init (SBI HSM start) sets the S-mode
         * PLIC threshold to MAX after CPU_UP_PREPARE runs.  Reset it here,
         * which fires after OpenSBI hands off to Xen on this CPU.
         */
        plic_context_init(plic_cpu_context[cpu]);

        /* CSR write must execute on the target CPU itself. */
        csr_set(CSR_SIE, BIT(IRQ_S_EXT, UL));

        break;

    default:
        printk("%s: unhandled action(%lu)\n", __func__, action);
        break;
    }

    return notifier_from_errno(rc);
}

static struct notifier_block cpu_nfb = {
    .notifier_call = cpu_callback,
};

static int __init cf_check plic_init(void)
{
    const struct dt_device_node *node = plic_info.node;
    unsigned int cpu, nr_plic_irqs, nr_contexts;
    unsigned int hwirq;
    int i, rc;
    paddr_t reg_phys;
    unsigned long reg_size;
    void __iomem *reg_base;
    struct plic_context *contexts, *cntx;
    unsigned long hart_id;

    rc = dt_property_read_u32(node, "riscv,ndev", &nr_plic_irqs);
    if ( !rc )
    {
        printk(XENLOG_ERR "%s: riscv,ndev property not available\n",
               node->full_name);
        return -EINVAL;
    }

    plic_info.num_irqs = nr_plic_irqs;

    dprintk(XENLOG_DEBUG, "PLIC: %u interrupt sources\n", nr_plic_irqs);

    nr_contexts = dt_number_of_irq(node);

    contexts = xvmalloc_array(struct plic_context, nr_contexts);
    if ( !contexts )
    {
        printk(XENLOG_ERR "%s: failed to allocate contexts\n", node->name);
        return -ENOMEM;
    }

    /*
     * Map only what we need: priority array + enable bitmap +
     * per-context threshold/claim registers.  The DT reg size covers the
     * full PLIC address space which is larger.
     */
    rc = dt_device_get_address(node, 0, &reg_phys, NULL);
    if ( rc )
    {
        printk(XENLOG_ERR "%s: failed to get register base address\n",
               node->full_name);
        xvfree(contexts);
        return rc;
    }

    reg_size = CONTEXT_BASE + nr_contexts * CONTEXT_PER_HART;

    dprintk(XENLOG_DEBUG, "PLIC reg_phys=%#lx reg_size=%#lx\n",
            reg_phys, reg_size);

    reg_base = ioremap(reg_phys, reg_size);
    if ( !reg_base )
    {
        xvfree(contexts);
        return -ENOMEM;
    }

    /* reg_base is permanently mapped; there is no teardown path for the PLIC. */
    plic_priv.reg_priority_base = reg_base + PRIORITY_BASE;

    for ( i = 0; i < nr_contexts; i++ )
    {
        struct dt_phandle_args args;

        cntx = &contexts[i];
        spin_lock_init(&cntx->reg_enable_lock);
        cntx->reg_base = reg_base + CONTEXT_BASE +
                         CONTEXT_PER_HART * i;
        cntx->reg_enable_base = reg_base + ENABLE_BASE +
                                ENABLE_PER_HART * i;

        rc = dt_parse_phandle_with_args(node, "interrupts-extended",
                                        "#interrupt-cells", i, &args);
        if ( rc || !args.np || !args.np->parent || !args.args_count )
        {
            dprintk(XENLOG_ERR, "%s: failed to parse irq for context %d\n",
                    node->name, i);
            continue;
        }

        /* Skip machine-mode contexts; only wire up supervisor-mode ones. */
        if ( args.args[0] != IRQ_S_EXT )
            continue;

        rc = dt_processor_hartid(args.np->parent, &hart_id);
        if ( rc )
        {
            dprintk(XENLOG_ERR, "%s: failed to get hart id for context %d\n",
                    node->name, i);
            continue;
        }
        cpu = hartid_to_cpuid(hart_id);
        if ( cpu >= NR_CPUS )
        {
            dprintk(XENLOG_ERR, "%s: hart %lu has no CPU for context %d\n",
                    node->name, hart_id, i);
            continue;
        }

        dprintk(XENLOG_DEBUG, "%s: context %d hart %lu -> CPU %u\n",
                node->name, i, hart_id, cpu);

        plic_cpu_context[cpu] = cntx;
        cpumask_set_cpu(cpu, &plic_priv.lmask);

        for ( hwirq = 1; hwirq <= nr_plic_irqs; hwirq++ )
            plic_context_disable_irq(cntx, hwirq);
    }

    if ( cpumask_empty(&plic_priv.lmask) )
    {
        printk(XENLOG_ERR "%s: no S-mode contexts found\n", node->full_name);
        iounmap(reg_base);
        xvfree(contexts);
        return -ENODEV;
    }

    rc = plic_cpu_init(smp_processor_id());
    if ( rc )
    {
        iounmap(reg_base);
        xvfree(contexts);
        return rc;
    }

    register_cpu_notifier(&cpu_nfb);

    /* Enable supervisor external interrupt */
    csr_set(CSR_SIE, BIT(IRQ_S_EXT, UL));

    return 0;
}

static int __init cf_check plic_irq_xlate(const uint32_t *intspec,
                                          unsigned int intsize,
                                          unsigned int *out_hwirq,
                                          unsigned int *out_type)
{
    if ( intsize < 1 )
        return -EINVAL;

    *out_hwirq = intspec[0];
    if ( out_type )
        *out_type = IRQ_TYPE_LEVEL_HIGH;

    return 0;
}

static unsigned int cf_check plic_irq_startup(struct irq_desc *desc)
{
    plic_irq_enable(desc);

    return 0;
}

static void cf_check plic_host_irq_end(struct irq_desc *desc)
{
    writel(desc->irq, plic_cpu_context[smp_processor_id()]->reg_base + CONTEXT_CLAIM);
}

static void cf_check plic_guest_irq_ack(struct irq_desc *desc)
{
    plic_claim_cntx[desc->irq] = plic_cpu_context[smp_processor_id()];
}

static void cf_check plic_guest_irq_end(struct irq_desc *desc)
{
    writel(desc->irq, plic_claim_cntx[desc->irq]->reg_base + CONTEXT_CLAIM);
}

static struct hw_interrupt_type plic_xen_irq_type = {
    .typename     = "PLIC",
    .startup      = plic_irq_startup,
    .enable       = plic_irq_enable,
    .disable      = plic_irq_disable,
    .end          = plic_host_irq_end,
    .set_affinity = plic_irq_set_affinity,
};

static struct hw_interrupt_type plic_guest_irq_type = {
    .typename     = "PLIC-guest",
    .startup      = plic_irq_startup,
    .enable       = plic_irq_enable,
    .disable      = plic_irq_disable,
    .ack          = plic_guest_irq_ack,
    .end          = plic_guest_irq_end,
    .set_affinity = plic_irq_set_affinity,
};

static void plic_handle_interrupt(struct cpu_user_regs *regs)
{
    unsigned int hwirq;
    unsigned int handled = 0;
    struct plic_context *cntx = plic_cpu_context[smp_processor_id()];

    while ( handled < PLIC_MAX_CLAIMS &&
            (hwirq = readl(cntx->reg_base + CONTEXT_CLAIM)) )
    {
        do_IRQ(regs, hwirq);
        handled++;
    }
}

static const struct intc_hw_operations plic_ops = {
    .info             = &plic_info,
    .host_irq_type    = &plic_xen_irq_type,
    .guest_irq_type   = &plic_guest_irq_type,
    .handle_interrupt = plic_handle_interrupt,
};

static const struct intc_hw_init_ops __initconst plic_init_ops = {
    .ops              = &plic_ops,
    .init             = plic_init,
};

static int __init cf_check plic_preinit(struct dt_device_node *node,
                                        const void *dat)
{
    if ( plic_info.node )
    {
        printk(XENLOG_ERR "Xen does not support more than one PLIC\n");

        return -ENODEV;
    }

    plic_info.node = node;
    dt_irq_xlate = plic_irq_xlate;

    register_intc_ops(&plic_init_ops);

    return 0;
}

static const struct dt_device_match __initconstrel plic_dt_match[] =
{
    DT_MATCH_COMPATIBLE("riscv,plic0"),
    DT_MATCH_COMPATIBLE("sifive,plic-1.0.0"),
    { /* sentinel */ },
};

DT_DEVICE_START(plic, "PLIC", DEVICE_INTERRUPT_CONTROLLER)
    .dt_match = plic_dt_match,
    .init = plic_preinit,
DT_DEVICE_END
