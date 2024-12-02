/* SPDX-License-Identifier: MIT */

/*
 * xen/arch/riscv/aplic.c
 *
 * RISC-V Advanced Platform-Level Interrupt Controller support
 *
 * Copyright (c) 2023-2024 Microchip.
 * Copyright (c) 2024 Vates
 */

#include <xen/device_tree.h>
#include <xen/errno.h>
#include <xen/init.h>
#include <xen/irq.h>
#include <xen/mm.h>
#include <xen/spinlock.h>
#include <xen/types.h>
#include <xen/vmap.h>

#include <asm/aplic.h>
#include <asm/device.h>
#include <asm/imsic.h>
#include <asm/intc.h>
#include <asm/riscv_encoding.h>

#define APLIC_DEFAULT_PRIORITY  1

static struct aplic_priv aplic;

static struct intc_info aplic_info = {
    .hw_version = INTC_APLIC,
    .node = NULL
};

static void aplic_init_hw_interrupts(void)
{
    int i;

    /* Disable all interrupts */
    for ( i = 0; i <= aplic_info.nr_irqs; i += 32 )
        aplic.regs->clrie[i] = -1U;

    /* Set interrupt type and default priority for all interrupts */
    for ( i = 1; i <= aplic_info.nr_irqs; i++ )
    {
        aplic.regs->sourcecfg[i - 1] = 0;
        aplic.regs->target[i - 1] = APLIC_DEFAULT_PRIORITY;
    }

    /* Clear APLIC domaincfg */
    aplic.regs->domaincfg = APLIC_DOMAINCFG_IE | APLIC_DOMAINCFG_DM;
}

static int __init aplic_init(void)
{
    int rc;
    dt_phandle imsic_phandle;
    uint32_t irq_range[2];
    const __be32 *prop;
    uint64_t size, paddr;
    struct dt_device_node *imsic_node;
    const struct dt_device_node *node = aplic_info.node;

    /* check for associated imsic node */
    rc = dt_property_read_u32(node, "msi-parent", &imsic_phandle);
    if ( !rc )
        panic("%s: IDC mode not supported\n", node->full_name);

    imsic_node = dt_find_node_by_phandle(imsic_phandle);
    if ( !imsic_node )
        panic("%s: unable to find IMSIC node\n", node->full_name);

    /* check imsic mode */
    rc = dt_property_read_u32_array(imsic_node, "interrupts-extended",
                                    irq_range, ARRAY_SIZE(irq_range));
    if ( rc && (rc != -EOVERFLOW) )
        panic("%s: unable to find interrupt-extended in %s node\n",
               node->full_name, imsic_node->full_name);

    if ( irq_range[1] == IRQ_M_EXT )
        /* machine mode imsic node, ignore this aplic node */
        return 0;

    rc = imsic_init(imsic_node);
    if ( rc )
        panic("%s: Failded to initialize IMSIC\n", node->full_name);

    /* Find out number of interrupt sources */
    rc = dt_property_read_u32(node, "riscv,num-sources", &aplic_info.nr_irqs);
    if ( !rc )
        panic("%s: failed to get number of interrupt sources\n",
              node->full_name);

    prop = dt_get_property(node, "reg", NULL);
    dt_get_range(&prop, node, &paddr, &size);
    if ( !paddr )
        panic("%s: first MMIO resource not found\n", node->full_name);

    aplic.paddr_start = paddr;
    aplic.paddr_end = paddr + size;
    aplic.size = size;

    aplic.regs = ioremap(paddr, size);
    if ( !aplic.regs )
        panic("%s: unable to map\n", node->full_name);

    /* Setup initial state APLIC interrupts */
    aplic_init_hw_interrupts();

    return 0;
}

static void aplic_set_irq_type(struct irq_desc *desc, unsigned int type)
{
    unsigned int irq = desc->irq - 1;

    spin_lock(&aplic.lock);
    switch(type) {
        case IRQ_TYPE_EDGE_RISING:
            aplic.regs->sourcecfg[irq] = APLIC_SOURCECFG_SM_EDGE_RISE;
            break;
        case IRQ_TYPE_EDGE_FALLING:
            aplic.regs->sourcecfg[irq] = APLIC_SOURCECFG_SM_EDGE_FALL;
            break;
        case IRQ_TYPE_LEVEL_HIGH:
            aplic.regs->sourcecfg[irq] = APLIC_SOURCECFG_SM_LEVEL_HIGH;
            break;
        case IRQ_TYPE_LEVEL_LOW:
            aplic.regs->sourcecfg[irq] = APLIC_SOURCECFG_SM_LEVEL_LOW;
            break;
        default:
            aplic.regs->sourcecfg[irq] = APLIC_SOURCECFG_SM_INACTIVE;
            break;
    }
    spin_unlock(&aplic.lock);
}

static void aplic_set_irq_priority(struct irq_desc *desc,
                                   unsigned int priority)
{
    /* No priority, do nothing */
}

static void aplic_irq_enable(struct irq_desc *desc)
{
    unsigned long flags;

    /*
     * TODO: Currently, APLIC is supported only with MSI interrupts.
     *       If APLIC without MSI interrupts is required in the future,
     *       this function will need to be updated accordingly.
     */
    ASSERT(aplic.imsic_cfg->is_used);

    ASSERT(spin_is_locked(&desc->lock));

    spin_lock_irqsave(&aplic.lock, flags);

    clear_bit(_IRQ_DISABLED, &desc->status);

    /* enable interrupt in IMSIC */
    imsic_irq_enable(desc->irq);

    /* enable interrupt in APLIC */
    aplic.regs->setienum = desc->irq;

    spin_unlock_irqrestore(&aplic.lock, flags);
}

static void aplic_irq_disable(struct irq_desc *desc)
{
    unsigned long flags;

    /*
     * TODO: Currently, APLIC is supported only with MSI interrupts.
     *       If APLIC without MSI interrupts is required in the future,
     *       this function will need to be updated accordingly.
     */
    ASSERT(aplic.imsic_cfg->is_used);

    ASSERT(spin_is_locked(&desc->lock));

    spin_lock_irqsave(&aplic.lock, flags);

    set_bit(_IRQ_DISABLED, &desc->status);

    /* disable interrupt in APLIC */
    aplic.regs->clrienum = desc->irq;

    /* disable interrupt in IMSIC */
    imsic_irq_disable(desc->irq);

    spin_unlock_irqrestore(&aplic.lock, flags);
}

static unsigned int aplic_irq_startup(struct irq_desc *desc)
{
    aplic_irq_enable(desc);

    return 0;
}

static void aplic_irq_shutdown(struct irq_desc *desc)
{
    aplic_irq_disable(desc);
}

static void aplic_irq_ack(struct irq_desc *desc)
{
    /* nothing to do */
}

static void aplic_host_irq_end(struct irq_desc *desc)
{
    /* nothing to do */
}

static unsigned int aplic_get_cpu_from_mask(const cpumask_t *cpumask)
{
    unsigned int cpu;
    cpumask_t possible_mask;

    cpumask_and(&possible_mask, cpumask, &cpu_possible_map);
    cpu = cpumask_any(&possible_mask);

    return cpu;
}

static void aplic_set_irq_affinity(struct irq_desc *desc, const cpumask_t *mask)
{
    unsigned int cpu;
    uint64_t group_index, base_ppn;
    uint32_t hhxw, lhxw ,hhxs, value;
    const struct imsic_config *imsic = aplic.imsic_cfg;

    /*
     * TODO: Currently, APLIC is supported only with MSI interrupts.
     *       If APLIC without MSI interrupts is required in the future,
     *       this function will need to be updated accordingly.
     */
    ASSERT(aplic.imsic_cfg->is_used);

    ASSERT(!cpumask_empty(mask));

    spin_lock(&aplic.lock);

    cpu = cpuid_to_hartid(aplic_get_cpu_from_mask(mask));
    hhxw = imsic->group_index_bits;
    lhxw = imsic->hart_index_bits;
    hhxs = imsic->group_index_shift - IMSIC_MMIO_PAGE_SHIFT * 2;
    base_ppn = imsic->msi[cpu].base_addr >> IMSIC_MMIO_PAGE_SHIFT;

    /* update hart and EEID in the target register */
    group_index = (base_ppn >> (hhxs + 12)) & (BIT(hhxw, UL) - 1);
    value = desc->irq;
    value |= cpu << APLIC_TARGET_HART_IDX_SHIFT;
    value |= group_index << (lhxw + APLIC_TARGET_HART_IDX_SHIFT) ;
    aplic.regs->target[desc->irq - 1] = value;

    spin_unlock(&aplic.lock);
}

static void aplic_handle_interrupt(unsigned long cause, struct cpu_user_regs *regs)
{
    /* disable to avoid more external interrupts */
    csr_clear(CSR_SIE, 1UL << IRQ_S_EXT);

    /* clear the pending bit */
    csr_clear(CSR_SIP, 1UL << IRQ_S_EXT);

    /* dispatch the interrupt */
    do_IRQ(regs, csr_swap(CSR_STOPEI, 0) >> TOPI_IID_SHIFT);

    /* enable external interrupts */
    csr_set(CSR_SIE, 1UL << IRQ_S_EXT);
}

static hw_irq_controller aplic_host_irq_type = {
    .typename     = "aplic",
    .startup      = aplic_irq_startup,
    .shutdown     = aplic_irq_shutdown,
    .enable       = aplic_irq_enable,
    .disable      = aplic_irq_disable,
    .ack          = aplic_irq_ack,
    .end          = aplic_host_irq_end,
    .set_affinity = aplic_set_irq_affinity,
};

static const struct intc_hw_operations aplic_ops = {
    .info                = &aplic_info,
    .init                = aplic_init,
    .host_irq_type       = &aplic_host_irq_type,
    .set_irq_priority    = aplic_set_irq_priority,
    .set_irq_type        = aplic_set_irq_type,
    .handle_interrupt    = aplic_handle_interrupt,
};

static int aplic_irq_xlate(const uint32_t *intspec, unsigned int intsize,
                           unsigned int *out_hwirq,
                           unsigned int *out_type)
{
    if ( intsize < 2 )
        return -EINVAL;

    /* Mapping 1:1 */
    *out_hwirq = intspec[0];

    if ( out_type )
        *out_type = intspec[1] & IRQ_TYPE_SENSE_MASK;

    return 0;
}

static int __init aplic_preinit(struct dt_device_node *node, const void *dat)
{
    if ( aplic_info.node )
    {
        printk("XEN doesn't support more than one S mode APLIC\n");
        return -ENODEV;
    }

    /* don't process if APLIC node is not for S mode */
    if ( dt_get_property(node, "riscv,children", NULL) )
        return -ENODEV;

    aplic_info.node = node;

    aplic.imsic_cfg = imsic_get_config();

    dt_irq_xlate = aplic_irq_xlate;

    spin_lock_init(&aplic.lock);

    register_intc_ops(&aplic_ops);

    /* Enable supervisor external interrupt */
    csr_set(CSR_SIE, 1UL << IRQ_S_EXT);

    return 0;
}

static const struct dt_device_match aplic_dt_match[] __initconst =
{
    DT_MATCH_COMPATIBLE("riscv,aplic"),
    { /* sentinel */ },
};

DT_DEVICE_START(aplic, "APLIC", DEVICE_INTERRUPT_CONTROLLER)
        .dt_match = aplic_dt_match,
        .init = aplic_preinit,
DT_DEVICE_END
