/* SPDX-License-Identifier: MIT */

/*
 * xen/arch/riscv/aplic.c
 *
 * RISC-V Advanced Platform-Level Interrupt Controller support
 *
 * Copyright (c) 2023-2024 Microchip.
 * Copyright (c) 2024-2025 Vates
 */

#include <xen/const.h>
#include <xen/device_tree.h>
#include <xen/errno.h>
#include <xen/init.h>
#include <xen/irq.h>
#include <xen/mm.h>
#include <xen/sched.h>
#include <xen/sections.h>
#include <xen/spinlock.h>
#include <xen/types.h>
#include <xen/vmap.h>

#include "aplic-priv.h"

#include <asm/device.h>
#include <asm/imsic.h>
#include <asm/intc.h>
#include <asm/io.h>
#include <asm/processor.h>
#include <asm/riscv_encoding.h>
#include <asm/smp.h>

static struct aplic_priv aplic = {
    .lock = SPIN_LOCK_UNLOCKED,
};

static struct intc_info __ro_after_init aplic_info = {
    .hw_variant = INTC_APLIC,
};

static bool aplic_msi_mode(void)
{
    return readl(&aplic.regs->domaincfg) & APLIC_DOMAINCFG_DM;
}

/*
 * The arrangement of IMSIC interrupt files in MMIO space follows a topology
 * defined by the RISC-V AIA specification. An IMSIC group is a set of
 * interrupt files (e.g., in a cluster or socket) co-located in memory.
 *
 * The physical address of an outgoing MSI is calculated by bitwise ORing a
 * Base Physical Page Number (Base PPN) with the group number (g), the
 * hart number relative to the group (h) and, for a supervisor-level
 * interrupt domain, the Guest Index:
 *
 *   ( Base PPN | (g << (HHXS + 12)) | (h << LHXS) | Guest Index ) << 12
 *
 * where Base PPN, HHXS, LHXS, HHXW and LHXW come from the {m,s}msiaddrcfg[h]
 * registers of the interrupt domain that sends the MSI:
 *
 * XLEN-1       HHXS+24          LHXS+12          12          0
 * |            |                |                |           |
 * ------------------------------------------------------------
 * |xxxx|   g   |xxxxxxxx|   h   |xxxx|Guest Index|     0     |
 * ------------------------------------------------------------
 *
 * - g: group number.
 * - h: hart number relative to the group.
 * - xxxx: remaining Base PPN bits; each gap may be zero-width.
 * - Guest Index: selects one of the 4 KiB pages right above the hart's own
 *   supervisor-level file, i.e. it starts at bit 12; LHXS must therefore be
 *   at least as large as the number of guest index bits.
 * - Bits 11:0: always zero because IMSIC files are 4 KiB page-aligned.
 *
 * For wired interrupts in MSI delivery mode (domaincfg.DM = 1), the APLIC
 * computes the MSI target address itself from the "Hart Index" field
 * (bits 31:18) of the corresponding target[i] register. This 14-bit field
 * holds both g and h:
 *
 * 13          lhxw+hhxw   lhxw       0
 * |           |           |          |
 * ------------------------------------
 * |     0     |     g     |    h     |
 * ------------------------------------
 *
 * - lhxw (Low Hart Index Width): the number of bits used for the hart number
 *   within a group.
 * - hhxw (High Hart Index Width): the number of bits used for the group
 *   number; the remaining bits of the field must be zero.
 *
 * The Guest Index isn't a part of it: for a supervisor-level interrupt domain
 * it has its own field (bits 17:12) in target[i].
 *
 * Because there are "xxxx" gaps (Base PPN bits) between the indices in the
 * physical address (depending on HHXS and LHXS), software must extract the
 * group and hart components separately and pack them into the APLIC-defined
 * Hart Index format to ensure correct MSI targeting.
 */
static unsigned long aplic_hart_index(unsigned int cpu)
{
    const struct imsic_config *imsic = imsic_get_config();
    const struct imsic_msi *msi = &imsic->msi[cpu];
    /* Low Hart Index Shift */
    unsigned int lhxs = imsic->guest_index_bits;
    /* Low Hart Index Width */
    unsigned int lhxw = imsic->hart_index_bits;
    /* High Hart Index Width */
    unsigned int hhxw = imsic->group_index_bits;
    /* High Hart Index Shift */
    unsigned int hhxs =
        imsic->group_index_shift - APLIC_xMSICFGADDR_PPN_SHIFT * 2;
    /*
     * msi->base_addr is the base of the MMIO regset this CPU's interrupt
     * files live in, and one regset can cover several harts; msi->offset
     * selects this CPU's block inside it. The Hart Index bits are part of
     * that offset, so both indexes have to be derived from the full address.
     */
    paddr_t target_addr = msi->base_addr + msi->offset;
    unsigned long tppn = target_addr >> APLIC_xMSICFGADDR_PPN_SHIFT;
    unsigned long g =
        (tppn >> APLIC_xMSICFGADDR_PPN_HHX_SHIFT(hhxs)) &
        APLIC_xMSICFGADDR_PPN_HHX_MASK(hhxw);
    unsigned long h =
        (tppn >> APLIC_xMSICFGADDR_PPN_LHX_SHIFT(lhxs)) &
        APLIC_xMSICFGADDR_PPN_LHX_MASK(lhxw);

    return (g << lhxw) | h;
}

/*
 * The target has to name the hart whose IMSIC holds the vCPU's guest
 * interrupt file, which is the pCPU recorded in vsfile_cpu. The caller has
 * to hold vsfile_lock until the result is written to the h/w, so that the
 * guest file id and that pCPU are read as a consistent pair.
 *
 * v->processor can't be used instead: during a migration it names the new
 * pCPU before the interrupt file is moved there. The lock doesn't keep the
 * result up to date, though: a value built just before a migration updates
 * the pair still targets the old file. The migration code therefore has to
 * call vaplic_reconfigure_target() once it has updated the pair, to rewrite
 * every source targeting the vCPU.
 *
 * A s/w file isn't tied to a pCPU: the MSI is taken in Xen's own interrupt
 * file (guest index 0) and injected from there, so there is no such pair to
 * keep consistent, and v->processor only selects the pCPU taking the MSI. It
 * doesn't matter if it goes stale when the vCPU moves: Xen keeps the EIE bits
 * of all sources set on every pCPU (see aplic_init_cpu_intc()).
 */
uint32_t aplic_msi_target_gen(const struct vcpu *v, unsigned int eiid)
{
    const struct vimsic_state *vimsic_state = v->arch.vimsic_state;
    unsigned int guest_id = vcpu_guest_file_id(v);
    unsigned int cpu = vimsic_state->vsfile_cpu;
    unsigned long hart_index;

    ASSERT(rw_is_locked(&vimsic_state->vsfile_lock));

    /*
     * The callers rely on the physical APLIC being in MSI delivery mode.
     * Checking that here rather than in each of them means none can be
     * missed should direct delivery mode ever be supported.
     */
    ASSERT(aplic_msi_mode());

    if ( cpu == CPU_NONE )
        cpu = v->processor;

    ASSERT(cpu < nr_cpu_ids);

    hart_index = aplic_hart_index(cpu);

    return MASK_INSR(eiid, APLIC_TARGET_EIID) |
           MASK_INSR(guest_id, APLIC_TARGET_GUEST_IDX) |
           MASK_INSR(hart_index, APLIC_TARGET_HART_IDX);
}

/* Dummy target: valid write to Xen's S-file, but IMSIC drops EIID 0. */
uint32_t aplic_msi_target_none(void)
{
    ASSERT(aplic_msi_mode());

    return MASK_INSR(aplic_hart_index(smp_processor_id()),
                     APLIC_TARGET_HART_IDX);
}

uint32_t aplic_hw_read_reg(unsigned int offset)
{
    unsigned long flags;
    uint32_t val;

    ASSERT((offset < aplic.size) && IS_ALIGNED(offset, sizeof(uint32_t)));

    spin_lock_irqsave(&aplic.lock, flags);
    val = readl((const volatile void __iomem *)aplic.regs + offset);
    spin_unlock_irqrestore(&aplic.lock, flags);

    return val;
}

void aplic_hw_write_reg(unsigned int offset, uint32_t value)
{
    unsigned long flags;

    ASSERT((offset < aplic.size) && IS_ALIGNED(offset, sizeof(uint32_t)));

    spin_lock_irqsave(&aplic.lock, flags);
    writel(value, (volatile void __iomem *)aplic.regs + offset);
    spin_unlock_irqrestore(&aplic.lock, flags);
}

/*
 * As needed, synchronize with all IOMMUs and APLICs to ensure that no
 * straggler MSIs will arrive at the old interrupt file after this step.
 */
void aplic_genmsi_barrier(void)
{
    const struct imsic_config *imsic = imsic_get_config();
    unsigned int cpu = smp_processor_id();
    unsigned long flags;
    uint32_t val;

    /*
     * imsic_sync_id() is nr_ids, which imsic_parse_node() limits to
     * IMSIC_MAX_ID, so it always fits into the EIID field.
     */
    BUILD_BUG_ON(IMSIC_MAX_ID > MASK_EXTR(~0U, APLIC_TARGET_EIID));
    ASSERT(imsic_sync_id(imsic) <= IMSIC_MAX_ID);

    val = MASK_INSR(aplic_hart_index(cpu), APLIC_TARGET_HART_IDX) |
          imsic_sync_id(imsic);

    spin_lock_irqsave(&aplic.lock, flags);

    writel(val, &aplic.regs->genmsi);

    while ( readl(&aplic.regs->genmsi) & APLIC_GENMSI_BUSY )
        cpu_relax();

    spin_unlock_irqrestore(&aplic.lock, flags);
}

static void __init aplic_init_hw_interrupts(void)
{
    unsigned int i;

    /*
     * Stop delivery, keeping the delivery mode, so that no source left
     * active by firmware can raise an interrupt while being made inactive.
     */
    writel(APLIC_DOMAINCFG_DM, &aplic.regs->domaincfg);

    /*
     * Make all sources inactive. Per the AIA spec, the pending and enable
     * bits and target[i] of an inactive source are then read-only zero.
     */
    for ( i = 0; i < aplic_info.num_irqs; i++ )
        writel(0, &aplic.regs->sourcecfg[i]);

    /* Xen supports only MSI delivery mode, so force it. */
    writel(APLIC_DOMAINCFG_IE | APLIC_DOMAINCFG_DM, &aplic.regs->domaincfg);
    if ( !aplic_msi_mode() )
        panic("APLIC: MSI delivery mode isn't supported\n");
}

static int __init cf_check aplic_init(void)
{
    dt_phandle imsic_phandle;
    const __be32 *prop;
    uint64_t size, paddr;
    const struct dt_device_node *imsic_node;
    const struct dt_device_node *node = aplic_info.node;
    const struct imsic_config *imsic;
    int rc;

    /* Check for associated imsic node */
    if ( !dt_property_read_u32(node, "msi-parent", &imsic_phandle) )
        panic("%s: IDC mode not supported\n", node->full_name);

    imsic_node = dt_find_node_by_phandle(imsic_phandle);
    if ( !imsic_node )
        panic("%s: unable to find IMSIC node\n", node->full_name);

    rc = imsic_init(imsic_node);
    if ( rc == IRQ_M_EXT )
        /* Machine mode imsic node, ignore this aplic node */
        return 0;

    if ( rc )
        panic("%s: Failed to initialize IMSIC\n", node->full_name);

    /* Find out number of interrupt sources */
    if ( !dt_property_read_u32(node, "riscv,num-sources",
                               &aplic_info.num_irqs) )
        panic("%s: failed to get number of interrupt sources\n",
              node->full_name);

    /*
     * Xen drives the APLIC in MSI delivery mode only, mapping each source 1:1
     * to an interrupt identity of its own IMSIC interrupt file: source i is
     * given EIID i (see aplic_set_irq_affinity()). Hence only the sources
     * numbered up to imsic_nr_free_ids() can be used: the identities above
     * are either reserved or not implemented.
     */
    imsic = imsic_get_config();
    if ( aplic_info.num_irqs > imsic_nr_free_ids(imsic) )
    {
        printk(XENLOG_WARNING
               "%s: only %u of %u interrupt sources usable with %u IMSIC identities\n",
               node->full_name, imsic_nr_free_ids(imsic), aplic_info.num_irqs,
               imsic->nr_ids);
        aplic_info.num_irqs = imsic_nr_free_ids(imsic);
    }

    guest_aplic_num_sources = min(GUEST_APLIC_MAX_SOURCES, aplic_info.num_irqs);

    if ( aplic_info.num_irqs > ARRAY_SIZE(aplic.regs->sourcecfg) )
        aplic_info.num_irqs = ARRAY_SIZE(aplic.regs->sourcecfg);

    prop = dt_get_property(node, "reg", NULL);
    dt_get_range(&prop, node, &paddr, &size);
    if ( !paddr )
        panic("%s: first MMIO resource not found\n", node->full_name);

    if ( !IS_ALIGNED(paddr, KB(4)) )
        panic("%s: paddr of memory-mapped control region should be 4Kb aligned:%#lx\n",
              __func__, paddr);

    if ( !IS_ALIGNED(size, KB(4)) || (size < KB(16)) )
        panic("%s: control region size must be >= 16KB and 4KB-aligned:%#lx\n",
              __func__, size);

    aplic.paddr_start = paddr;
    aplic.size = size;

    aplic.regs = ioremap(paddr, size);
    if ( !aplic.regs )
        panic("%s: unable to map\n", node->full_name);

    /* Setup initial state APLIC interrupts */
    aplic_init_hw_interrupts();

    return 0;
}

static void cf_check aplic_irq_enable(struct irq_desc *desc)
{
    /*
     * TODO: Currently, APLIC is supported only with MSI interrupts.
     *       If APLIC without MSI interrupts is required in the future,
     *       this function will need to be updated accordingly.
     */
    ASSERT(aplic_msi_mode());

    ASSERT(spin_is_locked(&desc->lock));

    spin_lock(&aplic.lock);

    desc->status &= ~IRQ_DISABLED;

    /* Enable interrupt in APLIC */
    writel(desc->irq, &aplic.regs->setienum);

    spin_unlock(&aplic.lock);
}

static void cf_check aplic_irq_disable(struct irq_desc *desc)
{
    /*
     * TODO: Currently, APLIC is supported only with MSI interrupts.
     *       If APLIC without MSI interrupts is required in the future,
     *       this function will need to be updated accordingly.
     */
    ASSERT(aplic_msi_mode());

    ASSERT(spin_is_locked(&desc->lock));

    spin_lock(&aplic.lock);

    /* Disable interrupt in APLIC */
    writel(desc->irq, &aplic.regs->clrienum);

    /*
     * fence(o, w) ensures the clrienum write (device output, o) is
     * globally visible before ->status is marked IRQ_DISABLED, as writel()
     * doesn't order device output (o) before subsequent memory writes (w).
     */
    RISCV_FENCE(o, w);

    desc->status |= IRQ_DISABLED;

    spin_unlock(&aplic.lock);
}

/*
 * An MSI which was already on its way when the IRQ got disabled is taken but
 * not handled by do_IRQ(). Make the source pending again in the APLIC, which
 * forwards it once the IRQ is enabled again, rather than lose it. A released
 * IRQ is left alone, so that no stale MSI reaches the source's next owner.
 */
static void cf_check aplic_irq_end(struct irq_desc *desc)
{
    ASSERT(spin_is_locked(&desc->lock));

    if ( !(desc->status & IRQ_DISABLED) || !desc->action )
        return;

    spin_lock(&aplic.lock);

    writel(desc->irq, &aplic.regs->setipnum);

    spin_unlock(&aplic.lock);
}

static unsigned int cf_check aplic_irq_startup(struct irq_desc *desc)
{
    aplic_irq_enable(desc);

    return 0;
}

static unsigned int aplic_get_cpu_from_mask(const cpumask_t *cpumask)
{
    cpumask_t mask;

    cpumask_and(&mask, cpumask, &cpu_online_map);

    return cpumask_any(&mask);
}

static void cf_check aplic_set_irq_affinity(struct irq_desc *desc, const cpumask_t *mask)
{
    unsigned int cpu = aplic_get_cpu_from_mask(mask);
    uint32_t value;

    /*
     * TODO: Currently, APLIC is supported only with MSI interrupts.
     *       If APLIC without MSI interrupts is required in the future,
     *       this function will need to be updated accordingly.
     */
    ASSERT(readl(&aplic.regs->domaincfg) & APLIC_DOMAINCFG_DM);

    ASSERT(!cpumask_empty(mask));

    ASSERT(spin_is_locked(&desc->lock));

    /*
     * desc->irq is used as the EIID as-is, which is only valid for APLIC
     * sources: they are numbered 1..num_irqs, with at most ARRAY_SIZE(target).
     */
    BUILD_BUG_ON(ARRAY_SIZE(aplic.regs->target) >
                 MASK_EXTR(~0U, APLIC_TARGET_EIID));
    ASSERT(desc->irq && desc->irq <= aplic_info.num_irqs);

    value = MASK_INSR(aplic_hart_index(cpu), APLIC_TARGET_HART_IDX) |
            desc->irq;

    spin_lock(&aplic.lock);

    writel(value, &aplic.regs->target[desc->irq - 1]);

    spin_unlock(&aplic.lock);
}

static void cf_check aplic_handle_interrupt(struct cpu_user_regs *regs)
{
    /* Disable to avoid more external interrupts */
    csr_clear(CSR_SIE, BIT(IRQ_S_EXT, UL));

    /* Clear the pending bit */
    csr_clear(CSR_SIP, BIT(IRQ_S_EXT, UL));

    /* Dispatch the interrupt */
    do_IRQ(regs, csr_swap(CSR_STOPEI, 0) >> TOPI_IID_SHIFT);

    /* Enable external interrupts */
    csr_set(CSR_SIE, BIT(IRQ_S_EXT, UL));
}

static void cf_check aplic_set_irq_type(struct irq_desc *desc,
                                        unsigned int type)
{
    /*
     * Interrupt 0 isn't possible based on the spec:
     *   Each of an APLIC’s interrupt sources has a fixed unique identity
     *   number in the range 1 to N, where N is the total number of sources at
     *   the APLIC. The number zero is not a valid interrupt identity number at
     *   an APLIC. The maximum number of interrupt sources an APLIC may support
     *   is 1023.
     *
     * Thereby interrupt 1 will correspond to bit 0 in sourcecfg[] register,
     * interrupt 2 ->sourcecfg[1] and so on.
     *
     * And that is the reason why we need -1.
     */
    unsigned int irq_bit = desc->irq - 1;

    ASSERT(spin_is_locked(&desc->lock));

    spin_lock(&aplic.lock);

    switch ( type )
    {
    case IRQ_TYPE_EDGE_RISING:
        writel(APLIC_SOURCECFG_SM_EDGE_RISE, &aplic.regs->sourcecfg[irq_bit]);
        break;

    case IRQ_TYPE_EDGE_FALLING:
        writel(APLIC_SOURCECFG_SM_EDGE_FALL, &aplic.regs->sourcecfg[irq_bit]);
        break;

    case IRQ_TYPE_LEVEL_HIGH:
        writel(APLIC_SOURCECFG_SM_LEVEL_HIGH, &aplic.regs->sourcecfg[irq_bit]);
        break;

    case IRQ_TYPE_LEVEL_LOW:
        writel(APLIC_SOURCECFG_SM_LEVEL_LOW, &aplic.regs->sourcecfg[irq_bit]);
        break;

    case IRQ_TYPE_NONE:
    case IRQ_TYPE_INVALID:
        writel(APLIC_SOURCECFG_SM_INACTIVE, &aplic.regs->sourcecfg[irq_bit]);
        break;

    default:
        panic("%s: APLIC doesnt support IRQ type: 0x%x?\n", __func__, type);
    }

    spin_unlock(&aplic.lock);
}

static int cf_check aplic_init_cpu_intc(void)
{
    /*
     * APLIC is used in MSI delivery mode only, so all of its S-domain state
     * is global. What is private to a CPU is its IMSIC S-file.
     */
    imsic_ids_local_delivery(true);

    /*
     * The MSI of APLIC source N carries identity N (see aplic_init()). The
     * EIE bits of all sources are kept set in the interrupt file of every
     * CPU, and a source is masked with its APLIC enable bit alone, which
     * stops its MSIs at their origin; for the IRQs routed to a guest,
     * vaplic_emulate_store() passes the guest's SETIE* and CLRIE* writes
     * straight through to the APLIC. Thus the EIE bits never have to follow
     * a source's mask, nor its TARGET register as that moves between CPUs.
     */
    imsic_ids_local_enable(1, aplic_info.num_irqs);

    return 0;
}

static const hw_irq_controller aplic_xen_irq_type = {
    .typename     = "aplic",
    .startup      = aplic_irq_startup,
    .shutdown     = aplic_irq_disable,
    .enable       = aplic_irq_enable,
    .disable      = aplic_irq_disable,
    .end          = aplic_irq_end,
    .set_affinity = aplic_set_irq_affinity,
};

static unsigned int cf_check aplic_guest_irq_startup(struct irq_desc *desc)
{
    BUG_ON("unimplemented");
}

/*
 * Put the h/w source back into its reset state, Inactive, so that nothing of
 * the guest's configuration of it is left for whoever gets the IRQ next: an
 * active source could still send MSIs to the guest interrupt file target[]
 * names, which may by then belong to a vCPU of another domain. An inactive
 * source has its enable and pending bits read-only zero.
 */
static void cf_check aplic_guest_irq_shutdown(struct irq_desc *desc)
{
    aplic_set_irq_type(desc, IRQ_TYPE_NONE);
}

/* Shared by ->enable() and ->disable(), which have no state. */
static void cf_check aplic_guest_irq_stub(struct irq_desc *desc)
{
    BUG_ON("unimplemented");
}

static void cf_check aplic_guest_set_irq_affinity(struct irq_desc *desc,
                                                  const cpumask_t *mask)
{
    BUG_ON("unimplemented");
}

static const hw_irq_controller aplic_guest_irq_type = {
    .typename     = "aplic-guest",
    .startup      = aplic_guest_irq_startup,
    .shutdown     = aplic_guest_irq_shutdown,
    .enable       = aplic_guest_irq_stub,
    .disable      = aplic_guest_irq_stub,
    .set_affinity = aplic_guest_set_irq_affinity,
};

static const struct intc_hw_operations aplic_ops = {
    .info                = &aplic_info,
    .init_cpu_intc       = aplic_init_cpu_intc,
    .host_irq_type       = &aplic_xen_irq_type,
    .guest_irq_type      = &aplic_guest_irq_type,
    .handle_interrupt    = aplic_handle_interrupt,
    .set_irq_type        = aplic_set_irq_type,
};

static const struct intc_hw_init_ops __initconstrel aplic_init_ops = {
    .ops                 = &aplic_ops,
    .init                = aplic_init,
};

static int cf_check aplic_irq_xlate(const uint32_t *intspec,
                                    unsigned int intsize,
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

    register_intc_ops(&aplic_init_ops);

    return 0;
}

static const struct dt_device_match __initconstrel aplic_dt_match[] =
{
    DT_MATCH_COMPATIBLE("riscv,aplic"),
    { /* sentinel */ },
};

DT_DEVICE_START(aplic, "APLIC", DEVICE_INTERRUPT_CONTROLLER)
    .dt_match = aplic_dt_match,
    .init = aplic_preinit,
DT_DEVICE_END
