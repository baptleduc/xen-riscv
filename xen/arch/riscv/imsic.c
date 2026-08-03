/* SPDX-License-Identifier: MIT */

/*
 * xen/arch/riscv/imsic.c
 *
 * RISC-V Incoming MSI Controller support
 *
 * (c) Microchip Technology Inc.
 * (c) Vates
 */

#include <xen/bitops.h>
#include <xen/const.h>
#include <xen/cpumask.h>
#include <xen/device_tree.h>
#include <xen/domain.h>
#include <xen/errno.h>
#include <xen/fdt-domain-build.h>
#include <xen/fdt-kernel.h>
#include <xen/init.h>
#include <xen/libfdt/libfdt.h>
#include <xen/macros.h>
#include <xen/rwlock.h>
#include <xen/sched.h>
#include <xen/smp.h>
#include <xen/spinlock.h>
#include <xen/vmap.h>
#include <xen/xvmalloc.h>

#include <asm/aia.h>
#include <asm/aplic.h>
#include <asm/atomic.h>
#include <asm/imsic.h>
#include <asm/io.h>
#include <asm/mmio.h>
#include <asm/p2m.h>
#include <asm/vaplic.h>

/*
 * Limits of the riscv,imsics DT properties, bounded by the width of the
 * matching field of the APLIC {s,m}msiaddrcfgh register as defined in AIA spec.
 */
#define IMSIC_MAX_GUEST_INDEX_BITS  7
#define IMSIC_MAX_GROUP_INDEX_BITS  7
#define IMSIC_MAX_GROUP_INDEX_SHIFT 55
#define IMSIC_MIN_GROUP_INDEX_SHIFT (IMSIC_MMIO_PAGE_SHIFT * 2)
#define IMSIC_MAX_HART_INDEX_BITS   15

#define IMSIC_HART_SIZE(guest_bits) (BIT(guest_bits, U) * IMSIC_MMIO_PAGE_SZ)

/*
 * Number of guest index bits in an MSI address targeting a domain's virtual
 * IMSIC. Zero: a guest is not a hypervisor itself, so it has no guest
 * interrupt files of its own to address, and a single S-file page per vCPU is
 * exposed.
 *
 * Everything sized off VIMSIC_HART_SIZE below follows automatically if this is
 * raised. What does not, and is guarded by BUILD_BUG_ON() at the point that
 * needs the change:
 *  - riscv,guest-index-bits in vimsic_make_domu_dt_node()
 *  - the guest index rejection in vimsic_mmio_write_op()
 */
#define VIMSIC_GUEST_INDEX_BITS 0
#define VIMSIC_HART_SIZE        IMSIC_HART_SIZE(VIMSIC_GUEST_INDEX_BITS)

struct imsic_mmios {
    paddr_t base_addr;
    unsigned long size;
};

static struct imsic_config imsic_cfg = {
    .lock = SPIN_LOCK_UNLOCKED,
};

/*
 * Number of MSIs available to a guest. Determined by the host interrupt
 * controller, so it is identical for every domain -- hence a single global
 * rather than a per-domain value.
 */
static unsigned int __ro_after_init guest_num_msis;

#define GUEST_IMSIC_COMPATIBLE "riscv,imsics"

/*
 * Value is inspired by what QEMU is using for riscv,num-ids property for IMSIC
 * node.
 */
#define GUEST_IMSIC_MAX_MSIS 255U

/*
 * The interrupt identities an IMSIC interrupt file provides are 0 (which is
 * never valid, but still occupies a bit) up to IMSIC_MAX_ID inclusive, so
 * IMSIC_MAX_ID + 1 bits have to be covered.
 *
 * Each EIx group covers IMSIC_EIX_GROUP_BITS identities, matching the
 * memory-resident interrupt file (MRIF) layout from the AIA spec, where
 * pending and enable bits are stored as pairs of 64-bit doublewords.
 */
#define IMSIC_MAX_EIX DIV_ROUND_UP(IMSIC_MAX_ID + 1, IMSIC_EIX_GROUP_BITS)
#define IMSIC_EIPx_PER_EIX (64 / IMSIC_EIPx_BITS)

/* Number of EIPx (and EIEx) registers needed to hold all interrupt IDs. */
#define IMSIC_NR_EIX       DIV_ROUND_UP(IMSIC_MAX_ID + 1, IMSIC_EIPx_BITS)

struct imsic_mrif_eix {
    uint64_t eip;
    uint64_t eie;
};

struct imsic_mrif {
    struct imsic_mrif_eix eix[IMSIC_MAX_EIX];
    unsigned long eithreshold;
    unsigned long eidelivery;
};

#define IMSIC_DISABLE_EIDELIVERY    0
#define IMSIC_ENABLE_EIDELIVERY     1
#define IMSIC_DISABLE_EITHRESHOLD   1
#define IMSIC_ENABLE_EITHRESHOLD    0

#define imsic_csr_read(c)       \
({                              \
    csr_write(CSR_SISELECT, c); \
    csr_read(CSR_SIREG);        \
})

#define imsic_csr_write(c, v)   \
do {                            \
    csr_write(CSR_SISELECT, c); \
    csr_write(CSR_SIREG, v);    \
} while (0)

#define imsic_csr_set(c, v)     \
do {                            \
    csr_write(CSR_SISELECT, c); \
    csr_set(CSR_SIREG, v);      \
} while (0)

#define imsic_csr_clear(c, v)   \
do {                            \
    csr_write(CSR_SISELECT, c); \
    csr_clear(CSR_SIREG, v);    \
} while (0)

#define imsic_vs_csr_swap(c, v)     \
({                                  \
    csr_write(CSR_VSISELECT, c);    \
    csr_swap(CSR_VSIREG, v);        \
})

#define imsic_vs_csr_set(c, v)      \
do {                                \
    csr_write(CSR_VSISELECT, c);    \
    csr_set(CSR_VSIREG, v);         \
} while (0)

#define imsic_vs_csr_write(c, v)    \
do {                                \
    csr_write(CSR_VSISELECT, c);    \
    csr_write(CSR_VSIREG, v);       \
} while (0)

/*
 * On RV64 an EIx group is the even-numbered register alone, whereas on
 * RV32 it is split into the even-numbered (low half) and the following
 * odd-numbered (high half) register. ireg names the first, even-numbered
 * register of such a group, among eip0..eip63 or eie0..eie63.
 */
static void imsic_eix_check(unsigned int ireg)
{
    ASSERT(!(ireg & 1));
    ASSERT((ireg >= IMSIC_EIP0 && ireg < IMSIC_EIP0 + 64) ||
           (ireg >= IMSIC_EIE0 && ireg < IMSIC_EIE0 + 64));
}

/* Write a whole EIx group. */
static void imsic_eix_write64(unsigned int ireg, uint64_t val)
{
    imsic_eix_check(ireg);
    imsic_vs_csr_write(ireg, val);
    if ( IS_ENABLED(CONFIG_RISCV_32) )
        imsic_vs_csr_write(ireg + 1, val >> 32);
}

/* Swap a whole EIx group. */
static uint64_t imsic_eix_swap64(unsigned int ireg, uint64_t val)
{
    uint64_t old;

    imsic_eix_check(ireg);
    old = imsic_vs_csr_swap(ireg, val);
    if ( IS_ENABLED(CONFIG_RISCV_32) )
        old |= (uint64_t)imsic_vs_csr_swap(ireg + 1, val >> 32) << 32;

    return old;
}

/* Set bits of a whole EIx group. */
static void imsic_eix_set64(unsigned int ireg, uint64_t val)
{
    imsic_eix_check(ireg);
    imsic_vs_csr_set(ireg, val);
    if ( IS_ENABLED(CONFIG_RISCV_32) )
        imsic_vs_csr_set(ireg + 1, val >> 32);
}

bool imsic_has_interrupt(const struct vcpu *vcpu)
{
    struct vimsic_state *imsic_state = vcpu->arch.vimsic_state;
    unsigned long flags;
    bool ret = false;

    /*
     * The IMSIC SW-file directly injects interrupt via hvip so
     * only check for interrupt when IMSIC VS-file is being used.
     */

    read_lock_irqsave(&imsic_state->vsfile_lock, flags);
    if ( imsic_state->vsfile_cpu != CPU_NONE )
        ret = !!(csr_read(CSR_HGEIP) & BIT(imsic_state->guest_file_id, UL));
    read_unlock_irqrestore(&imsic_state->vsfile_lock, flags);

    return ret;
}

unsigned int vcpu_guest_file_id(const struct vcpu *v)
{
    return ACCESS_ONCE(v->arch.vimsic_state->guest_file_id);
}

static void imsic_update_state(struct vcpu *v, unsigned int guest_file_id)
{
    unsigned long flags;
    struct vimsic_state *vimsic_state = v->arch.vimsic_state;
    unsigned int cpu = guest_file_id ? v->processor : CPU_NONE;
    void __iomem *vsfile_va = NULL;

    if ( guest_file_id )
        vsfile_va = imsic_cfg.msi[cpu].files_va +
                    guest_file_id * IMSIC_MMIO_PAGE_SZ;

    write_lock_irqsave(&vimsic_state->vsfile_lock, flags);
    vimsic_state->guest_file_id = guest_file_id;
    vimsic_state->vsfile_cpu = cpu;
    vimsic_state->msi_cpu = v->processor;
    vimsic_state->vsfile_va = vsfile_va;
    write_unlock_irqrestore(&vimsic_state->vsfile_lock, flags);
}

void __init imsic_ids_local_delivery(bool enable)
{
    if ( enable )
    {
        imsic_csr_write(IMSIC_EITHRESHOLD, IMSIC_ENABLE_EITHRESHOLD);
        imsic_csr_write(IMSIC_EIDELIVERY, IMSIC_ENABLE_EIDELIVERY);
    }
    else
    {
        imsic_csr_write(IMSIC_EITHRESHOLD, IMSIC_DISABLE_EITHRESHOLD);
        imsic_csr_write(IMSIC_EIDELIVERY, IMSIC_DISABLE_EIDELIVERY);
    }
}

/*
 * The *iselect value of the eipX (@base == IMSIC_EIP0) or eieX
 * (@base == IMSIC_EIE0) register holding the bit of interrupt identity @id.
 */
static unsigned long imsic_eix_isel(unsigned long base, unsigned long id)
{
    return base + (id / BITS_PER_LONG) * (BITS_PER_LONG / IMSIC_EIPx_BITS);
}

static void imsic_local_eix_update(unsigned long base_id, unsigned long num_id,
                                   bool pend, bool val)
{
    unsigned long id = base_id, last_id = base_id + num_id;

    while ( id < last_id )
    {
        unsigned long isel, ireg;
        unsigned long start_id = id & (__riscv_xlen - 1);
        unsigned long chunk = __riscv_xlen - start_id;
        unsigned long count = min(last_id - id, chunk);

        isel = imsic_eix_isel(pend ? IMSIC_EIP0 : IMSIC_EIE0, id);

        ireg = GENMASK(start_id + count - 1, start_id);

        id += count;

        if ( val )
            imsic_csr_set(isel, ireg);
        else
            imsic_csr_clear(isel, ireg);
    }
}

/*
 * Enable identities @first .. @first + @nr - 1 in the interrupt file of the
 * CPU this runs on. None of them may be a reserved one: the sync barrier
 * relies on the EIE bit of its identity being clear.
 */
void __init imsic_ids_local_enable(unsigned int first, unsigned int nr)
{
    unsigned long flags;

    ASSERT(first && first + nr - 1 <= imsic_nr_free_ids(&imsic_cfg));

    spin_lock_irqsave(&imsic_cfg.lock, flags);
    imsic_local_eix_update(first, nr, false, true);
    spin_unlock_irqrestore(&imsic_cfg.lock, flags);
}

static bool imsic_local_is_pending(unsigned int id)
{
    unsigned long isel = imsic_eix_isel(IMSIC_EIP0, id);
    unsigned long bit = BIT(id % BITS_PER_LONG, UL);

    return imsic_csr_read(isel) & bit;
}

/* Callers aren't intended to changed imsic_cfg so return const. */
const struct imsic_config *imsic_get_config(void)
{
    return &imsic_cfg;
}

static int __init imsic_get_parent_hartid(const struct dt_device_node *node,
                                          unsigned int index,
                                          unsigned long *hartid)
{
    int res;
    struct dt_phandle_args args;

    res = dt_parse_phandle_with_args(node, "interrupts-extended",
                                     "#interrupt-cells", index, &args);
    if ( !res )
        res = dt_processor_hartid(args.np->parent, hartid);

    return res;
}

/*
 * Parses IMSIC DT node.
 *
 * Returns 0 if initialization is successful, a negative value on failure,
 * or IRQ_M_EXT if the IMSIC node corresponds to a machine-mode IMSIC,
 * which should be ignored by the hypervisor.
 */
static int __init imsic_parse_node(const struct dt_device_node *node,
                            unsigned int *nr_parent_irqs,
                            unsigned int *nr_mmios)
{
    int rc;
    unsigned int tmp;
    paddr_t base_addr;
    uint32_t *irq_range;

    *nr_parent_irqs = dt_number_of_irq(node);
    if ( !*nr_parent_irqs )
        panic("%s: irq_num can't be 0. Check %s node\n", __func__,
              dt_node_full_name(node));

    irq_range = xvzalloc_array(uint32_t, *nr_parent_irqs * 2);
    if ( !irq_range )
        panic("%s: irq_range[] allocation failed\n", __func__);

    if ( (rc = dt_property_read_u32_array(node, "interrupts-extended",
                                          irq_range, *nr_parent_irqs * 2)) )
        panic("%s: unable to find interrupt-extended in %s node: %d\n",
              __func__, dt_node_full_name(node), rc);

    /* Check that interrupts-extended property is well-formed. */
    for ( unsigned int i = 2; i < (*nr_parent_irqs * 2); i += 2 )
    {
        if ( irq_range[i + 1] != irq_range[1] )
            panic("%s: mode[%u] != %u\n", __func__, i + 1, irq_range[1]);
    }

    if ( irq_range[1] == IRQ_M_EXT )
    {
        /* Machine mode imsic node, ignore it. */
        xvfree(irq_range);

        return IRQ_M_EXT;
    }

    xvfree(irq_range);

    /* Every shift done with values within these limits fits in a long. */
    BUILD_BUG_ON(IMSIC_MAX_GUEST_INDEX_BITS + IMSIC_MAX_HART_INDEX_BITS +
                 IMSIC_MMIO_PAGE_SHIFT >= BITS_PER_LONG);
    BUILD_BUG_ON(IMSIC_MAX_GROUP_INDEX_BITS + IMSIC_MAX_GROUP_INDEX_SHIFT >
                 BITS_PER_LONG);

    /* Find number of guest index bits */
    if ( !dt_property_read_u32(node, "riscv,guest-index-bits",
                               &imsic_cfg.guest_index_bits) )
        imsic_cfg.guest_index_bits = 0;

    if ( imsic_cfg.guest_index_bits > IMSIC_MAX_GUEST_INDEX_BITS )
    {
        printk(XENLOG_ERR "%s: guest index bits too big; max %d\n",
               dt_node_name(node), IMSIC_MAX_GUEST_INDEX_BITS);
        return -ENOENT;
    }

    /* Find number of HART index bits */
    if ( !dt_property_read_u32(node, "riscv,hart-index-bits",
                               &imsic_cfg.hart_index_bits) )
        /* Assume default value */
        imsic_cfg.hart_index_bits = fls(*nr_parent_irqs - 1);

    if ( imsic_cfg.hart_index_bits > IMSIC_MAX_HART_INDEX_BITS )
    {
        printk(XENLOG_ERR "%s: HART index bits too big; max %d\n",
               dt_node_name(node), IMSIC_MAX_HART_INDEX_BITS);
        return -ENOENT;
    }

    /* Find number of group index bits */
    if ( !dt_property_read_u32(node, "riscv,group-index-bits",
                               &imsic_cfg.group_index_bits) )
        imsic_cfg.group_index_bits = 0;

    if ( imsic_cfg.group_index_bits > IMSIC_MAX_GROUP_INDEX_BITS )
    {
        printk(XENLOG_ERR "%s: group index bits too big; max %d\n",
               dt_node_name(node), IMSIC_MAX_GROUP_INDEX_BITS);
        return -ENOENT;
    }

    /* Find first bit position of group index */
    if ( !dt_property_read_u32(node, "riscv,group-index-shift",
                               &imsic_cfg.group_index_shift) )
        imsic_cfg.group_index_shift = IMSIC_MIN_GROUP_INDEX_SHIFT;

    /* APLIC encodes the group shift as HHXS = E - 24, hence the minimum. */
    if ( imsic_cfg.group_index_shift < IMSIC_MIN_GROUP_INDEX_SHIFT ||
         imsic_cfg.group_index_shift > IMSIC_MAX_GROUP_INDEX_SHIFT )
    {
        printk(XENLOG_ERR
               "%s: group index shift out of range; should be in [%d, %d]\n",
               dt_node_name(node), IMSIC_MIN_GROUP_INDEX_SHIFT,
               IMSIC_MAX_GROUP_INDEX_SHIFT);
        return -ENOENT;
    }

    /*
     * With groups, the group index has to sit above the HART index: E >= k + D
     * in the terms of the AIA spec.
     */
    if ( imsic_cfg.group_index_bits &&
         imsic_cfg.group_index_shift < imsic_cfg.guest_index_bits +
                                       imsic_cfg.hart_index_bits +
                                       IMSIC_MMIO_PAGE_SHIFT )
    {
        printk(XENLOG_ERR "%s: group index shift overlaps HART index\n",
               dt_node_name(node));
        return -ENOENT;
    }

    /* Find number of interrupt identities */
    if ( !dt_property_read_u32(node, "riscv,num-ids", &imsic_cfg.nr_ids) )
    {
        printk(XENLOG_ERR "%s: number of interrupt identities not found\n",
               node->name);
        return -ENOENT;
    }

    if ( (imsic_cfg.nr_ids < IMSIC_MIN_ID) ||
         (imsic_cfg.nr_ids > IMSIC_MAX_ID) )
    {
        printk(XENLOG_ERR "%s: invalid number of interrupt identities\n",
               node->name);
        return -ENOENT;
    }

    /*
     * A guest interrupt file implements as many identities as
     * riscv,num-guest-ids says, or as many as the S-file does if it is
     * absent.
     */
    if ( !dt_property_read_u32(node, "riscv,num-guest-ids", &tmp) )
        tmp = imsic_cfg.nr_ids;

    if ( (tmp < IMSIC_MIN_ID) || (tmp > IMSIC_MAX_ID) )
    {
        printk(XENLOG_ERR
               "%s: invalid number of guest interrupt identities\n",
               node->name);
        return -ENOENT;
    }

    guest_num_msis = min(GUEST_IMSIC_MAX_MSIS, tmp);

    imsic_cfg.nr_eix = DIV_ROUND_UP(tmp + 1, IMSIC_EIX_GROUP_BITS);

    /* Compute base address */
    *nr_mmios = 0;
    rc = dt_device_get_address(node, *nr_mmios, &base_addr, NULL);
    if ( rc )
    {
        printk(XENLOG_ERR "%s: first MMIO resource not found: %d\n",
               dt_node_name(node), rc);
        return rc;
    }

    imsic_cfg.base_addr = base_addr;
    imsic_cfg.base_addr &= ~(BIT(imsic_cfg.guest_index_bits +
                                 imsic_cfg.hart_index_bits +
                                 IMSIC_MMIO_PAGE_SHIFT, UL) - 1);
    imsic_cfg.base_addr &= ~((BIT(imsic_cfg.group_index_bits, UL) - 1) <<
                             imsic_cfg.group_index_shift);

    /* Find number of MMIO register sets */
    do {
        ++*nr_mmios;
    } while ( !dt_device_get_address(node, *nr_mmios, &base_addr, NULL) );

    return 0;
}

void cf_check imsic_ctxt_switch_from(struct vcpu *p)
{
    struct vimsic_state *imsic_state = p->arch.vimsic_state;
    unsigned long flags;

    /*
     * A vCPU using the s/w IMSIC VS-file (guest_file_id == 0) has no h/w
     * VS-file bound to a physical CPU, so there is nothing to observe.
     */
    if ( !vcpu_guest_file_id(p) )
        return;

    /*
     * Start to observe the VS-file from HS-mode. HGEIP reports a
     * pending-and-enabled interrupt of the VS-file whether the vCPU runs or
     * not, but once it is switched out hstatus.VGEIN no longer selects the
     * file, so the interrupt isn't delivered to VS-mode. Setting the file's
     * bit in HGEIE turns it into an SGEI instead, which lets Xen wake the
     * vCPU up.
     *
     * An MSI is recorded in the VS-file's eip[] array until the guest claims
     * it, and HGEIP isn't latched but reflects whether the file currently
     * has a pending-and-enabled interrupt. Hence an interrupt which arrived
     * before this point raises an SGEI as soon as the bit is set in HGEIE;
     * nothing is lost in between.
     *
     * @p may have been switched in on this pCPU before its file was moved
     * here. Its bit in this pCPU's HGEIE would name a file of this pCPU, so
     * leave HGEIE alone then: the pCPU owning the file still observes it.
     */
    read_lock_irqsave(&imsic_state->vsfile_lock, flags);
    if ( imsic_state->vsfile_cpu == smp_processor_id() )
        csr_set(CSR_HGEIE, BIT(imsic_state->guest_file_id, UL));
    read_unlock_irqrestore(&imsic_state->vsfile_lock, flags);
}

void cf_check imsic_ctxt_switch_to(struct vcpu *n)
{
    struct vimsic_state *imsic_state = n->arch.vimsic_state;
    unsigned long flags;

    /* A s/w VS-file is never observed through HGEIP. */
    if ( !vcpu_guest_file_id(n) )
        return;

    /*
     * The vCPU is about to run, so hstatus.VGEIN delivers the VS-file's
     * interrupts to it directly and there is nothing left for Xen to observe.
     *
     * The file may not have been moved to this pCPU yet. Its bit in this
     * pCPU's HGEIE would name a file of this pCPU, so leave HGEIE alone.
     */
    read_lock_irqsave(&imsic_state->vsfile_lock, flags);
    if ( imsic_state->vsfile_cpu == smp_processor_id() )
        csr_clear(CSR_HGEIE, BIT(imsic_state->guest_file_id, UL));
    read_unlock_irqrestore(&imsic_state->vsfile_lock, flags);
}

/*
 * Map the physical IMSIC guest interrupt file (G-file) assigned to vCPU
 * into the domain's stage-2 guest-physical address space.
 *
 * In the machine's physical address space (SPA), each hart's IMSIC
 * supervisor-level file (S-file) is located at offset 0 of its address
 * block, followed contiguously by GEILEN guest files at offsets of
 * 1, 2, ..., N pages.
 *
 * Because a guest OS running in VS-mode expects its own supervisor-level
 * interrupt file to be at offset 0 of its guest-physical IMSIC block, the
 * hypervisor must use stage-2 address translation to map the vCPU's
 * guest-physical "supervisor" page (GPA offset 0) to the specific
 * physical guest file page (SPA offset guest_file_id) on the physical hart.
 *
 * A vCPU runs on the pCPU the scheduler picked for it (v->processor), and
 * the guest file it is given (guest_file_id, from the vGEIN allocator)
 * belongs to that very pCPU's IMSIC. A guest_file_id of 0 indicates that no
 * hardware guest file is selected (matching the architectural behavior where
 * vGEIN = 0 in the hstatus CSR selects no guest external interrupt source),
 * requiring the VS-file to be emulated in software.
 *
 * Consequently the mapping installed here is only valid as long as the vCPU
 * stays on that pCPU. When it migrates, a VS-file is acquired on the new
 * pCPU and mapped at the very same GFN, so the stale mapping needs no
 * explicit tear-down: it is simply replaced.
 *
 * The base guest-physical address advertised to the guest in the device
 * tree matches offset 0 of the vCPU's virtual IMSIC block. Stage-2
 * translation ensures that guest supervisor accesses to this page are
 * transparently routed to the real hardware VS-file granted to it on
 * the pCPU it currently runs on.
 */
int imsic_map_guest_file(struct vcpu *v, unsigned int vsfile_id)
{
    struct domain *d = v->domain;
    unsigned int cpu = v->processor;
    paddr_t gaddr = GUEST_IMSIC_S_BASE + (IMSIC_MMIO_PAGE_SZ * v->vcpu_id);
    paddr_t paddr, guest_offset;
    int res;

    /* Nothing to map in the case of sw interrupt file. */
    if ( !vsfile_id )
        return 0;

    guest_offset = vsfile_id * IMSIC_MMIO_PAGE_SZ;

    paddr = imsic_cfg.msi[cpu].base_addr + imsic_cfg.msi[cpu].offset +
            guest_offset;

#ifdef IMSIC_DEBUG
    dprintk(XENLOG_DEBUG,
            "%s: %pv: ga(%#"PRIpaddr") -> pa(%#"PRIpaddr"), cpu(%u), "
            "guest_file_id(%u) base_addr(%#"PRIpaddr") offset(%#lx)\n",
            __func__, v, gaddr, paddr, cpu, vsfile_id,
            imsic_cfg.msi[cpu].base_addr, imsic_cfg.msi[cpu].offset);
#endif

    res = map_regions_p2mt(d, gaddr_to_gfn(gaddr),
                           PFN_DOWN(IMSIC_MMIO_PAGE_SZ), maddr_to_mfn(paddr),
                           arch_dt_passthrough_p2m_type());
    if ( res )
        dprintk(XENLOG_ERR,
                "%s: Failed to map %#"PRIpaddr" to the guest at %#"PRIpaddr"\n",
                __func__, paddr, gaddr);

    return res;
}

static void imsic_unmap_guest_file(struct vcpu *v)
{
    int res;
    struct domain *d = v->domain;
    paddr_t gaddr = GUEST_IMSIC_S_BASE + (IMSIC_MMIO_PAGE_SZ * v->vcpu_id);

    res = unmap_regions_p2mt(d, gaddr_to_gfn(gaddr),
                             PFN_DOWN(IMSIC_MMIO_PAGE_SZ));
    if ( res )
        domain_crash(d, "failed to unmap guest IMSIC at %"PRIpaddr": %d\n",
                     gaddr, res);
}

int cf_check vcpu_imsic_init(struct vcpu *v)
{
    struct vimsic_state *imsic_state;

    /* Allocate IMSIC context */
    imsic_state = xvzalloc(struct vimsic_state);
    if ( !imsic_state )
        return -ENOMEM;

    /* Setup IMSIC context  */
    rwlock_init(&imsic_state->vsfile_lock);
    spin_lock_init(&imsic_state->swfile_extirq_lock);

    /*
     * xvzalloc() already cleared the context, so guest_file_id == 0, i.e. the
     * always-available s/w IMSIC VS-file. Only vsfile_cpu and msi_cpu need an
     * explicit initializer as their values for it are CPU_NONE rather than 0.
     */
    imsic_state->vsfile_cpu = CPU_NONE;
    imsic_state->msi_cpu = CPU_NONE;

    /*
     * guest_num_msis is the riscv,num-ids value advertised to the guest, and
     * identities run 1..riscv,num-ids, so the file has to cover one bit more
     * than that for the unusable identity 0.
     */
    imsic_state->nr_msis = guest_num_msis + 1;
    imsic_state->nr_eix = DIV_ROUND_UP(imsic_state->nr_msis, 64);

    /* Allocate SW interrupt file */
    imsic_state->swfile = xvzalloc(struct imsic_mrif);
    if ( !imsic_state->swfile )
    {
        XVFREE(imsic_state);
        return -ENOMEM;
    }

    v->arch.vimsic_state = imsic_state;

    return 0;
}

/*
 * Arguments of the imsic_vsfile_local_*() helpers, which work on a guest
 * interrupt file of the pCPU they run on. Those run on another pCPU go
 * through imsic_call_on_cpu(), which passes a single pointer, hence the
 * arguments are bundled.
 */
struct imsic_vsfile_data {
    /* Guest interrupt file to work on, i.e. the hstatus.VGEIN selecting it. */
    unsigned int hgei;
    /* Number of EIx groups to cover, see imsic_cfg.nr_eix. */
    unsigned int nr_eix;
    /* Where the interrupt file state is saved to or restored from. */
    struct imsic_mrif *mrif;
};

/* The state of this hart imsic_vsfile_select() changes. */
struct imsic_vsfile_ctx {
    unsigned long hstatus;
    unsigned long vsiselect;
};

/*
 * vsiselect/vsireg only reach the guest interrupt file selected by
 * hstatus.VGEIN, so point VGEIN at file @hgei of this hart for the accesses
 * which follow. hstatus and vsiselect hold the state of the vCPU running on
 * this pCPU: save them into @ctx, for imsic_vsfile_restore() to put back.
 */
static void imsic_vsfile_select(unsigned int hgei,
                                struct imsic_vsfile_ctx *ctx)
{
    unsigned long hstatus;

    ctx->vsiselect = csr_read(CSR_VSISELECT);
    ctx->hstatus = csr_read(CSR_HSTATUS);

    hstatus = ctx->hstatus & ~HSTATUS_VGEIN;
    hstatus |= MASK_INSR(hgei, HSTATUS_VGEIN);
    csr_write(CSR_HSTATUS, hstatus);
}

static void imsic_vsfile_restore(const struct imsic_vsfile_ctx *ctx)
{
    csr_write(CSR_HSTATUS, ctx->hstatus);
    csr_write(CSR_VSISELECT, ctx->vsiselect);
}

/*
 * Execute func() on the pCPU which owns the IMSIC interrupt file func() is
 * going to work with.
 *
 * An IMSIC VS-file is reachable only through hstatus.VGEIN of the hart the
 * file belongs to, and a guest interrupt file index is meaningless on any
 * other hart, so such work always has to be done by that very hart.
 *
 * The local case runs with IRQs disabled to provide func() with the same
 * environment it is given when it is called from the function call IPI
 * handler.
 */
static void imsic_call_on_cpu(unsigned int cpu, void (*func)(void *),
                              struct imsic_vsfile_data *data)
{
    if ( cpu == smp_processor_id() )
    {
        unsigned long flags;

        local_irq_save(flags);
        func(data);
        local_irq_restore(flags);
    }
    else
        on_selected_cpus(cpumask_of(cpu), func, data, 1);
}

/*
 * Ensure that all the MSIs the APLIC has already generated for the hart this
 * runs on have really reached the hart's IMSIC.
 *
 * The barrier is the one described by the AIA specification in
 * "Synchronizing interactions between a hart and the APLIC": ask the APLIC to
 * send an MSI to the hart's supervisor-level interrupt file and wait until it
 * shows up as pending there; earlier MSIs to the hart's guest interrupt files
 * have then arrived too. As it says nothing about MSIs on their way to any
 * other hart, it has to be executed by the pCPU owning the interrupt file the
 * MSIs were being sent to.
 */
static void cf_check imsic_aplic_sync(void *unused)
{
    imsic_local_eix_update(imsic_sync_id(&imsic_cfg), 1, true, false);

    /*
     * The clear above must reach the IMSIC before the extempore MSI sets the
     * bit again, otherwise the bit stays clear and the loop below never ends.
     * FENCE treats a CSR write as device output (O), which neither
     * spin_lock() nor the "fence w,o" of writel() in aplic_genmsi_barrier()
     * orders before the write to genmsi.
     */
    RISCV_FENCE(o, o);

    aplic_genmsi_barrier();

    while ( !imsic_local_is_pending(imsic_sync_id(&imsic_cfg)) )
        cpu_relax();
}

/*
 * Make sure that all the MSIs the h/w APLIC has already sent to @v's IMSIC
 * interrupt file have arrived there.
 *
 * The barrier has to be executed by the pCPU owning the file, so for a file
 * owned by another pCPU an IPI is sent, which has to be done with IRQs
 * enabled.
 *
 * vsfile_lock can't be held across the barrier: the IPI takes IRQs enabled,
 * while the write side is taken with IRQs disabled, by imsic_update_state()
 * when @v acquires a file on the very pCPU the IPI goes to, so the two would
 * wait for each other. Nor is it needed, should @v be migrated meanwhile:
 *  - the migration does the barrier for the old file itself before moving its
 *    state into the new one, and it is done by @v itself before it enters the
 *    guest again;
 *  - MSIs are redirected to the new file only after it has been published,
 *    so whatever reaches the new file was sent after the lookup done here.
 */
void vcpu_imsic_aplic_barrier(const struct vcpu *v)
{
    struct vimsic_state *imsic = v->arch.vimsic_state;
    unsigned long flags;
    unsigned int cpu;

    read_lock_irqsave(&imsic->vsfile_lock, flags);
    cpu = imsic->vsfile_cpu;
    read_unlock_irqrestore(&imsic->vsfile_lock, flags);

    /* With no interrupt file, there is nothing an MSI can be on its way to. */
    if ( !imsic_is_hw_vsfile(cpu) )
        return;

    imsic_call_on_cpu(cpu, imsic_aplic_sync, NULL);
}

static void imsic_swfile_extirq_update(struct vcpu *v);

/*
 * Make interrupt identity @iid pending in @v's IMSIC interrupt file, as an MSI
 * addressed to that file would. An identity an IMSIC would ignore is ignored
 * here too.
 *
 * For the s/w interrupt file, i.e. while @v has no h/w one, that means setting
 * the identity's pending bit in the MRIF and re-evaluating the VS-level
 * external interrupt.
 */
void vcpu_imsic_inject(struct vcpu *v, unsigned int iid)
{
    struct vimsic_state *imsic = v->arch.vimsic_state;
    unsigned long flags;

    /* Identity 0 and identities the file doesn't implement are ignored. */
    if ( !iid || iid > guest_num_msis )
        return;

    read_lock_irqsave(&imsic->vsfile_lock, flags);

    if ( imsic_is_hw_vsfile(imsic->vsfile_cpu) )
    {
        writel(iid, imsic->vsfile_va + IMSIC_MMIO_SETIPNUM_LE);

        /*
         * Keep the write ahead of the release of the read side, whose barrier
         * orders only memory accesses.
         */
        RISCV_FENCE(o, w);
    }
    else
    {
        struct imsic_mrif_eix *eix = &imsic->swfile->eix[iid / 64];

        /* Producers may run concurrently, as each only sets one EIP bit. */
        set_bit(iid & (64 - 1), (unsigned long *)&eix->eip);
        imsic_swfile_extirq_update(v);
    }

    read_unlock_irqrestore(&imsic->vsfile_lock, flags);
}

static void imsic_vsfile_local_clear(const struct imsic_vsfile_data *idata)
{
    unsigned int i;
    struct imsic_vsfile_ctx ctx;
    unsigned long flags;

    /* We can only zero-out if we have an IMSIC VS-file */
    if ( !idata->hgei )
        return;

    /*
     * A free VS-file is never observed from HS-mode: every path which frees
     * one clears its HGEIE bit through imsic_vsfile_local_read_clear() on the
     * pCPU owning it, before vgein_release() hands the file out again.
     */
    ASSERT(!(csr_read(CSR_HGEIE) & BIT(idata->hgei, UL)));

    /* Nothing on this pCPU is to run with the file selected meanwhile. */
    local_irq_save(flags);

    imsic_vsfile_select(idata->hgei, &ctx);

    imsic_vs_csr_write(IMSIC_EIDELIVERY, 0);
    imsic_vs_csr_write(IMSIC_EITHRESHOLD, 0);

    for ( i = 0; i < idata->nr_eix; i++ )
    {
        imsic_eix_write64(IMSIC_EIP0 + i * 2, 0);
        imsic_eix_write64(IMSIC_EIE0 + i * 2, 0);
    }

    imsic_vsfile_restore(&ctx);

    local_irq_restore(flags);
}

/*
 * Stop observing an interrupt file which a vCPU leaves when it moves to
 * another pCPU, by clearing the bit imsic_ctxt_switch_from() set.
 */
static void imsic_local_hgeie_clear(unsigned int hgei)
{
    csr_clear(CSR_HGEIE, BIT(hgei, UL));
}

static void imsic_vsfile_local_read_clear(
    const struct imsic_vsfile_data *idata)
{
    unsigned int i;
    struct imsic_mrif *mrif = idata->mrif;
    struct imsic_vsfile_ctx ctx;

    imsic_local_hgeie_clear(idata->hgei);

    imsic_vsfile_select(idata->hgei, &ctx);

    /*
     * No atomic accessors are needed to store the values into the MRIF here,
     * as imsic_vsfile_move() always passes it a pointer to a temporary MRIF
     * on the stack.
     */
    mrif->eidelivery = imsic_vs_csr_swap(IMSIC_EIDELIVERY, 0);
    mrif->eithreshold = imsic_vs_csr_swap(IMSIC_EITHRESHOLD, 0);
    for ( i = 0; i < idata->nr_eix; i++ )
    {
        mrif->eix[i].eip = imsic_eix_swap64(IMSIC_EIP0 + i * 2, 0);
        mrif->eix[i].eie = imsic_eix_swap64(IMSIC_EIE0 + i * 2, 0);
    }

    imsic_vsfile_restore(&ctx);
}

/*
 * Make sure that the MSIs already sent to the interrupt file @data names have
 * arrived there, then save and clear the file. Both have to be done by the
 * pCPU owning the file, and doing them together takes a single IPI.
 */
static void cf_check imsic_vsfile_local_drain(void *data)
{
    const struct imsic_vsfile_data *idata = data;

    imsic_aplic_sync(data);
    imsic_vsfile_local_read_clear(idata);
}

void cf_check vcpu_imsic_deinit(struct vcpu *v)
{
    struct vimsic_state *imsic_state = v->arch.vimsic_state;

    /* vcpu_imsic_init() may have failed or not run at all. */
    if ( !imsic_state )
        return;

    /*
     * Only a vCPU which has never run can get here so far, as domains can't
     * be destroyed yet. Tearing down one which has run would first require
     * cutting off the interrupt producers which may still aim at its
     * interrupt files, and giving its HW VS-file back.
     */
    ASSERT(v->arch.last_cpu == CPU_NONE);

    XVFREE(imsic_state->swfile);
    XVFREE(v->arch.vimsic_state);
}

/*
 * Initialize the imsic_cfg structure based on the IMSIC DT node.
 *
 * Returns 0 if initialization is successful, a negative value on failure,
 * or IRQ_M_EXT if the IMSIC node corresponds to a machine-mode IMSIC,
 * which should be ignored by the hypervisor.
 */
int __init imsic_init(const struct dt_device_node *node)
{
    int rc;
    unsigned long reloff, hartid, group_size, nr_slots = 0;
    unsigned int nr_parent_irqs, index, nr_handlers = 0;
    paddr_t base_addr;
    unsigned int nr_mmios;
    struct imsic_mmios *mmios;
    struct imsic_msi *msi = NULL;

    /* Parse IMSIC node */
    rc = imsic_parse_node(node, &nr_parent_irqs, &nr_mmios);
    /*
     * If machine mode imsic node => ignore it.
     * If rc < 0 => parsing of IMSIC DT node failed.
     */
    if ( (rc == IRQ_M_EXT) || (rc < 0) )
        return rc;

    /* Allocate MMIO resource array */
    mmios = xvzalloc_array(struct imsic_mmios, nr_mmios);
    if ( !mmios )
    {
        rc = -ENOMEM;
        goto imsic_init_err;
    }

    msi = xvzalloc_array(struct imsic_msi, nr_cpu_ids);
    if ( !msi )
    {
        rc = -ENOMEM;
        goto imsic_init_err;
    }

    /* Address space of one group: BIT(hart_index_bits) hart slots. */
    group_size = BIT(imsic_cfg.guest_index_bits +
                     imsic_cfg.hart_index_bits +
                     IMSIC_MMIO_PAGE_SHIFT, UL);

    /* Check MMIO register sets */
    for ( unsigned int i = 0; i < nr_mmios; i++ )
    {
        unsigned long offset;

        rc = dt_device_get_address(node, i, &mmios[i].base_addr,
                                   &mmios[i].size);
        if ( rc )
        {
            printk(XENLOG_ERR "%s: unable to parse MMIO regset %u\n",
                   node->name, i);
            goto imsic_init_err;
        }

        base_addr = mmios[i].base_addr;
        base_addr &= ~(group_size - 1);
        base_addr &= ~((BIT(imsic_cfg.group_index_bits, UL) - 1) <<
                       imsic_cfg.group_index_shift);
        if ( base_addr != imsic_cfg.base_addr )
        {
            rc = -EINVAL;
            printk(XENLOG_ERR "%s: address mismatch for regset %u\n",
                   node->name, i);
            goto imsic_init_err;
        }

        /* A register set must not run past the end of its group. */
        offset = mmios[i].base_addr & (group_size - 1);
        if ( mmios[i].size > group_size - offset )
        {
            rc = -EINVAL;
            printk(XENLOG_ERR
                   "%s: IMSIC MMIO regset %u (offset %#lx + size %#lx) exceeds group size %#lx\n",
                   node->name, i, offset, mmios[i].size, group_size);
            goto imsic_init_err;
        }

        /* The last slot may be cut short, see the lookup below. */
        nr_slots += DIV_ROUND_UP(mmios[i].size,
                                 IMSIC_HART_SIZE(imsic_cfg.guest_index_bits));
    }

    /*
     * Parent irq i is given hart slot i, counting slots across the register
     * sets in order. A slot with no hart behind it therefore shifts every
     * later irq one slot early, onto the previous hart's interrupt file.
     * Counting can't tell that from harmless unused slots at the end, hence
     * only a warning.
     */
    if ( nr_slots > nr_parent_irqs )
        printk(XENLOG_WARNING
               "%s: %lu hart slots in IMSIC MMIO regsets for %u parent irqs\n",
               node->name, nr_slots, nr_parent_irqs);

    /* Configure handlers for target CPUs */
    for ( unsigned int i = 0; i < nr_parent_irqs; i++ )
    {
        unsigned int cpu;

        rc = imsic_get_parent_hartid(node, i, &hartid);
        if ( rc )
        {
            printk(XENLOG_WARNING "%s: cpu ID for parent irq%u not found\n",
                   node->name, i);
            continue;
        }

        /*
         * hartid_to_cpuid() returns CPU_NONE for a hart Xen doesn't know, so
         * the range has to be checked before msi[] is indexed at all.
         */
        cpu = hartid_to_cpuid(hartid);
        if ( cpu >= nr_cpu_ids )
        {
            printk(XENLOG_WARNING
                   "%s: unsupported hart ID=%#lx for parent irq%u\n",
                   node->name, hartid, i);
            continue;
        }

        /*
         * If .base_addr is not 0, it indicates that the CPU has already been
         * found.
         * In this case, skip re-initialization to avoid duplicate setup.
         * Also, print a warning message to signal that the DTS should be
         * reviewed for possible duplication.
         */
        if ( msi[cpu].base_addr )
        {
            printk("%s: cpu%u is found twice in interrupts-extended prop\n",
                   node->name, cpu);
            continue;
        }

        /* Find MMIO location of MSI page */
        reloff = i * IMSIC_HART_SIZE(imsic_cfg.guest_index_bits);
        for ( index = 0; index < nr_mmios; index++ )
        {
            if ( reloff < mmios[index].size )
                break;

            /*
             * MMIO region size may not be aligned to
             * IMSIC_HART_SIZE(guest_index_bits) if
             * holes are present.
             */
            reloff -= ROUNDUP(mmios[index].size,
                              IMSIC_HART_SIZE(imsic_cfg.guest_index_bits));
        }

        if ( index == nr_mmios )
        {
            printk(XENLOG_WARNING "%s: MMIO not found for parent irq%u\n",
                   node->name, i);
            continue;
        }

        if ( !IS_ALIGNED(mmios[index].base_addr + reloff, IMSIC_MMIO_PAGE_SZ) )
        {
            printk(XENLOG_WARNING "%s: MMIO address %#lx is not aligned on a page\n",
                   node->name, mmios[index].base_addr + reloff);

            continue;
        }

        msi[cpu].base_addr = mmios[index].base_addr;
        msi[cpu].offset = reloff;

        msi[cpu].files_va =
            ioremap(msi[cpu].base_addr + msi[cpu].offset,
                    IMSIC_HART_SIZE(imsic_cfg.guest_index_bits));
        if ( !msi[cpu].files_va )
        {
            printk(XENLOG_ERR
                   "%s: failed to map the interrupt files of cpu%u\n",
                   node->name, cpu);
            rc = -ENOMEM;
            goto imsic_init_err;
        }

        nr_handlers++;
    }

    if ( !nr_handlers )
    {
        printk(XENLOG_ERR "%s: No CPU handlers found\n", node->name);
        rc = -ENODEV;
        goto imsic_init_err;
    }

    /* Enable local interrupt delivery */
    imsic_ids_local_delivery(true);

    imsic_cfg.msi = msi;

    xvfree(mmios);

    return 0;

 imsic_init_err:
    xvfree(mmios);
    if ( msi )
    {
        for ( unsigned int i = 0; i < nr_cpu_ids; i++ )
            if ( msi[i].files_va )
                iounmap(msi[i].files_va);
        xvfree(msi);
    }

    return rc;
}

static int __init guest_imsic_make_reg_property(struct domain *d, void *fdt)
{
    paddr_t size = VIMSIC_HART_SIZE * d->max_vcpus;
    __be32 regs[4] = {
        cpu_to_be32(GUEST_IMSIC_S_BASE >> 32),
        cpu_to_be32(GUEST_IMSIC_S_BASE),
        cpu_to_be32(size >> 32),
        cpu_to_be32(size),
    };

    return fdt_property(fdt, "reg", regs, sizeof(regs));
}

static int __init guest_imsic_set_interrupt_extended_prop(struct domain *d,
                                                          void *fdt)
{
    unsigned int cpu, pos = 0;
    __be32 *irq_ext;
    int res;

    irq_ext = xvzalloc_array(__be32, d->max_vcpus * 2);
    if ( !irq_ext )
        return -ENOMEM;

    for ( cpu = 0; cpu < d->max_vcpus; cpu++ )
    {
        char buf[64];
        uint32_t phandle;

        snprintf(buf, ARRAY_SIZE(buf), "/cpus/cpu@%u/interrupt-controller", cpu);
        phandle = fdt_get_phandle(fdt, fdt_path_offset(fdt, buf));

        if ( !phandle )
        {
            res = -ENODEV;
            goto out;
        }

        irq_ext[pos++] = cpu_to_be32(phandle);
        irq_ext[pos++] = cpu_to_be32(IRQ_S_EXT);
    }

    res = fdt_property(fdt, "interrupts-extended", irq_ext,
                       d->max_vcpus * 2 * sizeof(*irq_ext));

 out:
    xvfree(irq_ext);

    return res;
}

int __init vimsic_make_domu_dt_node(struct kernel_info *kinfo,
                                    unsigned int *phandle)
{
    int res;
    void *fdt = kinfo->fdt;
    char vimsic_name[32];
    unsigned int vimsic_phandle;

    res = snprintf(vimsic_name, ARRAY_SIZE(vimsic_name), "/soc/imsic@%lx",
                   GUEST_IMSIC_S_BASE);
    if ( res >= ARRAY_SIZE(vimsic_name) )
    {
        dprintk(XENLOG_DEBUG, "vimsic name is truncated\n");
        return -ENOBUFS;
    }

    res = fdt_begin_node(fdt, vimsic_name);
    if ( res )
        return res;

    res = fdt_property_string(fdt, "compatible", GUEST_IMSIC_COMPATIBLE);
    if ( res )
        return res;

    res = guest_imsic_make_reg_property(kinfo->bd.d, fdt);
    if ( res )
        return res;

    res = guest_imsic_set_interrupt_extended_prop(kinfo->bd.d, fdt);
    if ( res )
        return res;

    res = fdt_property_u32(fdt, "riscv,num-ids", guest_num_msis);
    if ( res )
        return res;

    /* A non-zero guest index needs riscv,guest-index-bits in the DT node. */
    BUILD_BUG_ON(VIMSIC_GUEST_INDEX_BITS != 0);

    res = fdt_property(fdt, "msi-controller", NULL, 0);
    if ( res )
        return res;

    res = fdt_property_u32(fdt, "#msi-cells", 0);
    if ( res )
        return res;

    res = fdt_property(fdt, "interrupt-controller", NULL, 0);
    if ( res )
        return res;

    res = fdt_property_u32(fdt, "#interrupt-cells", 0);
    if ( res )
        return res;

    vimsic_phandle = alloc_phandle(kinfo);
    if ( !vimsic_phandle )
        return -EOVERFLOW;

    res = fdt_property_cell(fdt, "phandle", vimsic_phandle);
    if ( res )
        return res;

    if ( phandle )
        *phandle = vimsic_phandle;

    return fdt_end_node(fdt);
}

static void imsic_vsfile_local_update(const struct imsic_vsfile_data *idata)
{
    unsigned int i;
    const struct imsic_mrif *mrif = idata->mrif;
    struct imsic_vsfile_ctx ctx;
    unsigned long flags;

    /* We can only update if we have a HW IMSIC context */
    if ( !idata->hgei )
        return;

    /*
     * No atomic accessors are needed to read the values out of the MRIF here,
     * as this is always called with a pointer to a temporary MRIF on the
     * stack.
     */

    /* Nothing on this pCPU is to run with the file selected meanwhile. */
    local_irq_save(flags);

    imsic_vsfile_select(idata->hgei, &ctx);

    for ( i = 0; i < idata->nr_eix; i++ )
    {
        imsic_eix_set64(IMSIC_EIP0 + i * 2, mrif->eix[i].eip);
        imsic_eix_set64(IMSIC_EIE0 + i * 2, mrif->eix[i].eie);
    }

    imsic_vs_csr_write(IMSIC_EITHRESHOLD, mrif->eithreshold);
    imsic_vs_csr_write(IMSIC_EIDELIVERY, mrif->eidelivery);

    imsic_vsfile_restore(&ctx);

    local_irq_restore(flags);
}

/*
 * Take a h/w guest interrupt file on the pCPU @v runs on and make it the
 * vCPU's one.
 *
 * hstatus.VGEIN is deliberately left alone: it must only point at a file
 * which already holds the vCPU's interrupt state, and the file taken here is
 * zeroed, which is all the state only a vCPU which hasn't run yet has. Hence
 * it is up to the caller to set hstatus.VGEIN at the right moment, see
 * imsic_vsfile_set_vgein().
 *
 * Returns the id of the file, or 0, with the domain crashed, if none could be
 * taken.
 */
static unsigned int imsic_vsfile_acquire(struct vcpu *v)
{
    unsigned int cpu = v->processor;
    struct imsic_vsfile_data vsfile_data = { .nr_eix = imsic_cfg.nr_eix };
    unsigned int vsfile_id;
    int rc;

    /* @v's file is cleared below through the CSRs of this pCPU. */
    ASSERT(cpu == smp_processor_id());

    vsfile_id = vgein_assign(v);
    if ( !vsfile_id )
    {
        /*
         * vgein_assign() returns 0 when no free h/w guest interrupt file is
         * available. s/w guest interrupt files aren't supported yet, so such
         * a vCPU can't be run.
         */
        domain_crash(v->domain,
                     "%pv: no free h/w guest interrupt file on CPU%u\n",
                     v, cpu);
        return 0;
    }

    vsfile_data.hgei = vsfile_id;

    /* The file could still hold the state of its previous owner */
    imsic_vsfile_local_clear(&vsfile_data);

    rc = imsic_map_guest_file(v, vsfile_id);
    if ( rc )
    {
        vgein_release(v, vsfile_id, cpu);

        /* Can't continue w/o correctly mapped IMSIC interrupt file */
        domain_crash(v->domain,
                     "%pv: failed to map h/w guest interrupt file %u: %d\n",
                     v, vsfile_id, rc);
        return 0;
    }

    /*
     * TODO: Modify the relevant translation tables at all IOMMUs so that MSIs
     *       for this virtual interrupt file are sent to this physical one.
     */
    if ( iommu_enabled )
        printk_once("IMSIC: IOMMU MSI retargeting is not implemented\n");

    imsic_update_state(v, vsfile_id);

    return vsfile_id;
}

/* Make guest interrupt file @hgei the source of @v's VS-level interrupts. */
static void imsic_vsfile_set_vgein(struct vcpu *v, unsigned int hgei)
{
    struct cpu_user_regs *regs = vcpu_guest_cpu_user_regs(v);

    regs->hstatus &= ~HSTATUS_VGEIN;
    regs->hstatus |= MASK_INSR(hgei, HSTATUS_VGEIN);
}

#ifdef CONFIG_RISCV_32
#define IMSIC_LR_SC_SUFFIX "w"
#else
#define IMSIC_LR_SC_SUFFIX "d"
#endif

static unsigned long imsic_mrif_atomic_rmw(unsigned long *ptr,
                                           unsigned long new_val,
                                           unsigned long wr_mask)
{
    unsigned long old_val, tmp;

    asm volatile (
        "0: lr." IMSIC_LR_SC_SUFFIX ".aq %[old], %[mem]\n"
        "   and     %[tmp], %[old], %[mask]\n"
        "   or      %[tmp], %[tmp], %[val]\n"
        "   sc." IMSIC_LR_SC_SUFFIX ".rl %[tmp], %[tmp], %[mem]\n"
        "   bnez    %[tmp], 0b"
        : [mem] "+A" (*ptr), [old] "=&r" (old_val), [tmp] "=&r" (tmp)
        : [mask] "r" (~wr_mask), [val] "r" (new_val & wr_mask)
        : "memory");

    return old_val;
}

#undef IMSIC_LR_SC_SUFFIX

/*
 * Read-modify-write the MRIF register selected by @isel.
 *
 * Returns:
 *   0       - success; if @val is non-NULL it receives the previous value.
 *   -ENOENT - @isel is a reserved slot within the IMSIC iselect range. Per
 *             the AIA spec such slots are RAZ/WI, so the caller treats this
 *             as success (read zero, ignore the write).
 *   -EINVAL - @isel names an EIP/EIE register that does not exist for this
 *             vCPU (index >= nr_eix, or an odd index on RV64). The caller
 *             raises an illegal-instruction trap.
 */
static int imsic_mrif_rmw(struct imsic_mrif *mrif, unsigned int nr_eix,
                          unsigned long isel, unsigned long *val,
                          unsigned long new_val, unsigned long wr_mask)
{
    struct imsic_mrif_eix *eix;
    unsigned long *ei, num, eix_idx, old_val = 0;
    bool pend;

    switch ( isel )
    {
    case IMSIC_EIDELIVERY:
        old_val = imsic_mrif_atomic_rmw(&mrif->eidelivery,
                                        new_val, wr_mask & 0x1);
        break;

    case IMSIC_EITHRESHOLD:
        old_val = imsic_mrif_atomic_rmw(&mrif->eithreshold,
                                        new_val, wr_mask & IMSIC_MAX_ID);
        break;

    case IMSIC_EIP0 ... (IMSIC_EIP0 + IMSIC_NR_EIX - 1):
    case IMSIC_EIE0 ... (IMSIC_EIE0 + IMSIC_NR_EIX - 1):
        pend = (isel < IMSIC_EIE0);
        num = pend ? (isel - IMSIC_EIP0) : (isel - IMSIC_EIE0);
        eix_idx = num / IMSIC_EIPx_PER_EIX;

        if ( eix_idx >= nr_eix )
            return -EINVAL;
        eix = &mrif->eix[eix_idx];

        ei = (unsigned long *)(pend ? &eix->eip : &eix->eie);

        /* On RV64 only the even-numbered EIPx/EIEx registers exist. */
        if ( !IS_ENABLED(CONFIG_RISCV_32) && (num & 1) )
            return -EINVAL;

        /* On RV32 an odd register is the upper half of the 64-bit field. */
        ei += num & 1;

        /* Bit0 of EIP0 or EIE0 is read-only */
        if ( !num )
            wr_mask &= ~BIT(0, UL);

        old_val = imsic_mrif_atomic_rmw(ei, new_val, wr_mask);
        break;

    default:
        return -ENOENT;
    }

    if ( val )
        *val = old_val;

    return 0;
}

/*
 * A plain read is enough here: MRIF fields are accessed as naturally aligned
 * unsigned long (the 64-bit EIx groups one unsigned long at a time), so
 * read_atomic() cannot tear, and every reader either runs under
 * swfile_extirq_lock or is racing with MSI delivery in a way no barrier
 * could resolve. See the commit message for why this diverges from the
 * fetch_or(0) used by the KVM reference implementation.
 */
static inline unsigned long imsic_mrif_atomic_read(const unsigned long *ptr)
{
    return read_atomic(ptr);
}

/*
 * Read a whole 64-bit EIx group of an MRIF, one unsigned long at a time: on
 * RV32 the group spans two of them, low half first.
 */
static uint64_t imsic_mrif_eix_read64(const uint64_t *ptr)
{
    const unsigned long *p = (const unsigned long *)ptr;
    uint64_t val = imsic_mrif_atomic_read(&p[0]);

    if ( IS_ENABLED(CONFIG_RISCV_32) )
        val |= (uint64_t)imsic_mrif_atomic_read(&p[1]) << 32;

    return val;
}

/* Set bits of a whole 64-bit EIx group of an MRIF, laid out the same way. */
static void imsic_mrif_eix_or64(uint64_t *ptr, uint64_t val)
{
    atomic_long_t *p = (atomic_long_t *)ptr;

    atomic_long_fetch_or(val, &p[0]);
    if ( IS_ENABLED(CONFIG_RISCV_32) )
        atomic_long_fetch_or(val >> 32, &p[1]);
}

static uint32_t imsic_mrif_topei(const struct imsic_mrif *mrif,
                                 unsigned int nr_eix, unsigned int nr_msis)
{
    unsigned long eithreshold = imsic_mrif_atomic_read(&mrif->eithreshold);
    unsigned int max_msi = (eithreshold && eithreshold <= nr_msis) ?
                           eithreshold : nr_msis;

    for ( unsigned int ei = 0; ei < nr_eix; ei++ )
    {
        const struct imsic_mrif_eix *eix = &mrif->eix[ei];
        uint64_t eipend = imsic_mrif_eix_read64(&eix->eie) &
                          imsic_mrif_eix_read64(&eix->eip);
        unsigned int imin;
        unsigned int imax;

        if ( !eipend )
            continue;

        imin = ei * 64;
        imax = ((imin + 64) < max_msi) ? imin + 64 : max_msi;

        /* ID 0 is not a valid interrupt identity. */
        for ( unsigned int i = (!imin) ? 1 : imin; i < imax; i++ )
        {
            if ( eipend & BIT(i - imin, ULL) )
                return (i << TOPI_IID_SHIFT) | i;
        }
    }

    return 0;
}

static void imsic_swfile_extirq_update(struct vcpu *v)
{
    struct vimsic_state *imsic = v->arch.vimsic_state;
    struct imsic_mrif *mrif = imsic->swfile;
    unsigned long flags;

    /*
     * The critical section is necessary during external interrupt
     * updates to avoid the risk of losing interrupts due to potential
     * interruptions between reading topei and updating pending status.
     */

    spin_lock_irqsave(&imsic->swfile_extirq_lock, flags);

    if ( imsic_mrif_atomic_read(&mrif->eidelivery) &&
         imsic_mrif_topei(mrif, imsic->nr_eix, imsic->nr_msis) )
        vcpu_set_interrupt(v, IRQ_VS_EXT);
    else
        vcpu_unset_interrupt(v, IRQ_VS_EXT);

    spin_unlock_irqrestore(&imsic->swfile_extirq_lock, flags);
}

int vcpu_imsic_rmw(struct vcpu *v, unsigned long isel, unsigned long *val,
                   unsigned long new_val, unsigned long wr_mask)
{
    struct vimsic_state *imsic = v->arch.vimsic_state;
    int rc = 0;

    /* A domain without a virtual IMSIC has no interrupt file to access. */
    if ( !imsic )
        return -EINVAL;

    /*
     * With a HW guest interrupt file the hardware handles every access to a
     * register which exists. What still traps, e.g. an access to an
     * odd-numbered EIPx/EIEx register on RV64, is to one which doesn't.
     */
    if ( vcpu_guest_file_id(v) )
        return -EINVAL;

    if ( isel == IMSIC_TOPEI )
    {
        /* Read pending and enabled interrupt with highest priority */
        uint32_t topei = imsic_mrif_topei(imsic->swfile, imsic->nr_eix,
                                          imsic->nr_msis);
        if ( val )
            *val = topei;

        /* Writes ignore value and clear top pending interrupt */
        if ( topei && wr_mask )
        {
            struct imsic_mrif_eix *eix;

            topei >>= TOPI_IID_SHIFT;

            eix = &imsic->swfile->eix[topei / 64];

            clear_bit(topei & (64 - 1), (unsigned long *)&eix->eip);
        }
    }
    else
    {
        rc = imsic_mrif_rmw(imsic->swfile, imsic->nr_eix, isel,
                            val, new_val, wr_mask);

        /* A reserved iselect slot (-ENOENT) is RAZ/WI, i.e. not an error. */
        if ( rc == -ENOENT )
        {
            if ( val )
                *val = 0;
            rc = 0;
        }
    }

    if ( !rc && wr_mask )
        imsic_swfile_extirq_update(v);

    return rc;
}

/*
 * Give a vCPU which is about to run for the first time its first h/w guest
 * interrupt file, on the pCPU it runs on.
 */
void imsic_vsfile_attach(struct vcpu *v)
{
    unsigned int hgei;

    if ( !aia_usable() )
        return;

    ASSERT(!imsic_is_hw_vsfile(v->arch.vimsic_state->vsfile_cpu));

    /*
     * Zero-out, map and start to use the IMSIC VS-file. With none taken, the
     * vCPU uses its s/w file, with the supervisor file of this pCPU taking the
     * MSIs of its h/w sources.
     */
    hgei = imsic_vsfile_acquire(v);
    if ( !hgei )
        imsic_update_state(v, 0);

    /*
     * A target the guest has programmed for the vCPU so far reached only the
     * stored copy, as there was no file to point the h/w register at.
     */
    vaplic_reconfigure_target(v);

    /*
     * The vCPU has never run yet, so the just zeroed out file is all the
     * interrupt state it has and hstatus.VGEIN can be pointed at it at once.
     */
    imsic_vsfile_set_vgein(v, hgei);
}

/*
 * Whether the interrupt file of @curr, the vCPU running on this pCPU, is
 * served by another pCPU, i.e. has to be moved here by imsic_migrate_vcpu():
 * a h/w file of another pCPU, or a s/w file whose MSIs the supervisor file of
 * another pCPU takes. A vCPU which hasn't been given a file yet has none to
 * move.
 *
 * No lock is needed: msi_cpu of a running vCPU is changed only by the vCPU
 * itself, in imsic_vsfile_attach() or imsic_migrate_vcpu().
 */
static bool imsic_vsfile_needs_move(const struct vcpu *curr)
{
    unsigned int cpu = ACCESS_ONCE(curr->arch.vimsic_state->msi_cpu);

    ASSERT(curr == current);

    return imsic_is_hw_vsfile(cpu) && cpu != smp_processor_id();
}

static void imsic_swfile_update(struct vcpu *v,
                                const struct imsic_mrif *mrif,
                                unsigned int nr_mrif_eix)
{
    struct vimsic_state *vimsic_state = v->arch.vimsic_state;
    struct imsic_mrif *smrif = vimsic_state->swfile;
    /* @mrif holds only as many eix words as the caller read out. */
    unsigned int nr_eix = min(vimsic_state->nr_eix, nr_mrif_eix);

    imsic_mrif_atomic_rmw(&smrif->eidelivery, mrif->eidelivery, ULONG_MAX);
    imsic_mrif_atomic_rmw(&smrif->eithreshold, mrif->eithreshold, ULONG_MAX);

    for ( unsigned int i = 0; i < nr_eix; i++ )
    {
        imsic_mrif_eix_or64(&smrif->eix[i].eip, mrif->eix[i].eip);
        imsic_mrif_eix_or64(&smrif->eix[i].eie, mrif->eix[i].eie);
    }

    imsic_swfile_extirq_update(v);
}

static void imsic_swfile_read_and_clear(struct vcpu *v,
                                        struct imsic_mrif *mrif)
{
    struct vimsic_state *imsic_state = v->arch.vimsic_state;

    /*
     * imsic_mrif_atomic_xyz() isn't needed here: the new VS-file has already
     * been published and all the producers redirected to it, so nothing can
     * touch the SW-file any more, and @mrif points to a temporary MRIF on the
     * stack.
     */

    memcpy(mrif, imsic_state->swfile, sizeof(*mrif));

    memset(imsic_state->swfile, 0, sizeof(*imsic_state->swfile));
    vcpu_unset_interrupt(v, IRQ_VS_EXT);
}

/*
 * Wait until the MSIs the h/w APLIC has already sent to the s/w file of a
 * vCPU, i.e. to the supervisor file of @old_cpu, have arrived there. Called
 * once the APLIC producers have been pointed at another interrupt file.
 *
 * Such an MSI may still be pending in that supervisor file afterwards: it is
 * taken there as any other, and forwarded to whichever file of the vCPU is
 * published by then.
 */
static void imsic_swfile_sync(unsigned int old_cpu)
{
    imsic_call_on_cpu(old_cpu, imsic_aplic_sync,
                      &(struct imsic_vsfile_data){ .hgei = 0 });
}

/*
 * Move @v from its h/w VS-file, @old_vsfile_id of @old_cpu, to its s/w file.
 */
static void imsic_vsfile_release(struct vcpu *v, unsigned int old_vsfile_id,
                                 unsigned int old_cpu)
{
    struct imsic_mrif tmrif = { };

    /*
     * Publish the s/w file: no guest file id, and the supervisor file of this
     * pCPU takes the MSIs of the vCPU's h/w sources.
     */
    imsic_update_state(v, 0);

    /*
     * Re-point the APLIC producers at the supervisor file of this pCPU:
     * guest_file_id was zeroed above, so vaplic_reconfigure_target() generates
     * the s/w target. This must happen before the read-and-clear below:
     * otherwise an MSI arriving between the drain and the redirect would land
     * in the about-to-be-freed VS-file and be lost.
     */
    vaplic_reconfigure_target(v);

    /* Purge the G-stage mapping */
    imsic_unmap_guest_file(v);

    /* TODO: Purge the IOMMU mapping */

    /*
     * Synchronize with the APLIC, so that no straggler MSI reaches the old
     * VS-file anymore, then read and clear its register state, all on the pCPU
     * owning it.
     */
    imsic_call_on_cpu(old_cpu, imsic_vsfile_local_drain,
                      &(struct imsic_vsfile_data){
                          .hgei = old_vsfile_id,
                          .nr_eix = imsic_cfg.nr_eix,
                          .mrif = &tmrif,
                      });

    /* Update register state in IMSIC SW-file */
    imsic_swfile_update(v, &tmrif, imsic_cfg.nr_eix);

    /* Free-up old IMSIC VS-file */
    vgein_release(v, old_vsfile_id, old_cpu);
}

/*
 * Move @v to its s/w file, with the supervisor file of this pCPU taking the
 * MSIs of its h/w sources, from its h/w VS-file @old_vsfile_id of @old_cpu,
 * or from its s/w file, if @old_vsfile_id is 0, served by @old_cpu.
 */
static void imsic_migrate_vcpu_to_swfile(struct vcpu *v,
                                         unsigned int old_vsfile_id,
                                         unsigned int old_cpu)
{
    if ( old_vsfile_id )
    {
        imsic_vsfile_release(v, old_vsfile_id, old_cpu);
        return;
    }

    /*
     * The producers already target a supervisor file, just the one of the
     * wrong pCPU, so redirecting them is enough.
     */
    imsic_update_state(v, 0);
    vaplic_reconfigure_target(v);
    imsic_swfile_sync(old_cpu);
}

/*
 * Migrate @v to @new_vsfile_id, a h/w VS-file of this pCPU which has already
 * been published for @v, from its h/w VS-file @old_vsfile_id of @old_cpu, or
 * from its s/w file, if @old_vsfile_id is 0, served by @old_cpu.
 */
static void imsic_migrate_vcpu_to_hwfile(struct vcpu *v,
                                         unsigned int new_vsfile_id,
                                         unsigned int old_vsfile_id,
                                         unsigned int old_cpu)
{
    struct imsic_vsfile_data vsfile_data = {
        .hgei = new_vsfile_id,
        .nr_eix = imsic_cfg.nr_eix,
        .mrif = &(struct imsic_mrif){ },
    };

    /*
     * If any interrupts at an APLIC are forwarded by MSIs to the old interrupt
     * file, reconfigure the APLIC to send them to the new interrupt file.
     */
    vaplic_reconfigure_target(v);

    if ( old_vsfile_id )
    {
        /*
         * Synchronize with the APLIC, so that no straggler MSI reaches the old
         * interrupt file anymore, then read and clear the old file's register
         * state into the MRIF. Both have to be done by the pCPU owning the old
         * file.
         */
        imsic_call_on_cpu(old_cpu, imsic_vsfile_local_drain,
                          &(struct imsic_vsfile_data){
                              .hgei = old_vsfile_id,
                              .nr_eix = vsfile_data.nr_eix,
                              .mrif = vsfile_data.mrif,
                          });

        /* Free-up old IMSIC VS-file */
        vgein_release(v, old_vsfile_id, old_cpu);
    }
    else
    {
        imsic_swfile_sync(old_cpu);
        imsic_swfile_read_and_clear(v, vsfile_data.mrif);
    }

    /* Restore register state in the new IMSIC VS-file */
    imsic_vsfile_local_update(&vsfile_data);
}

/*
 * Move the h/w guest interrupt file of @v to the pCPU @v runs on, following
 * "Migrating a virtual hart to a different guest interrupt file" in the AIA
 * spec. Only called by imsic_migrate_vcpu(), see the requirements there.
 */
static void imsic_vsfile_move(struct vcpu *v)
{
    struct vimsic_state *imsic_state = v->arch.vimsic_state;
    unsigned long flags;
    unsigned int new_vsfile_id;
    unsigned int old_vsfile_id;
    unsigned int old_cpu;

    ASSERT(local_irq_is_enabled());
    ASSERT(imsic_vsfile_needs_move(v));

    read_lock_irqsave(&imsic_state->vsfile_lock, flags);
    old_vsfile_id = imsic_state->guest_file_id;
    old_cpu = imsic_state->msi_cpu;
    read_unlock_irqrestore(&imsic_state->vsfile_lock, flags);

    /*
     * At this point, all interrupt producers are still using the old IMSIC
     * interrupt file. Allocate and clear the new one before redirecting
     * anything to it.
     */

    /*
     * Zero-out, map and start to use the new IMSIC VS-file. With none taken,
     * the vCPU stays on, or is moved to, its s/w file.
     */
    new_vsfile_id = imsic_vsfile_acquire(v);

    if ( new_vsfile_id )
        imsic_migrate_vcpu_to_hwfile(v, new_vsfile_id, old_vsfile_id, old_cpu);
    else
        imsic_migrate_vcpu_to_swfile(v, old_vsfile_id, old_cpu);

    /* Point hstatus.VGEIN at the new IMSIC VS-file, or at none (0) */
    imsic_vsfile_set_vgein(v, new_vsfile_id);
}

/*
 * Make the h/w guest interrupt file of @curr belong to the pCPU @curr runs on.
 *
 * Has to be called by @curr itself, right before it enters the guest, hence
 * with IRQs disabled (see the ASSERT()s below). The scheduler moves a vCPU
 * to another pCPU only while the vCPU is descheduled. While @curr is current,
 * it can neither run elsewhere nor be moved, which makes it the right
 * moment to move its file.
 */
void cf_check imsic_migrate_vcpu(struct vcpu *curr)
{
    ASSERT(curr == current);
    ASSERT(!local_irq_is_enabled());

    if ( !imsic_vsfile_needs_move(curr) )
        return;

    /*
     * The move maps the new file into the guest's G-stage, which takes the
     * p2m lock, and sends IPIs to the pCPU owning the old file: both need
     * IRQs enabled.
     */
    local_irq_enable();
    imsic_vsfile_move(curr);
    local_irq_disable();
}

static enum io_state cf_check vimsic_mmio_read_op(struct vcpu *v,
                                                  mmio_info_t *info)
{
    /* Every byte of an interrupt file's page reads as zero. */
    info->data = 0;
    return IO_HANDLED;
}

static enum io_state cf_check vimsic_mmio_write_op(struct vcpu *v,
                                                   const mmio_info_t *info)
{
    /*
     * Everything is derived from the offset into the region rather than from
     * the address itself, so that the layout below doesn't also depend on
     * GUEST_IMSIC_S_BASE being aligned to a whole hart block.
     */
    paddr_t off = info->gpa - GUEST_IMSIC_S_BASE;
    unsigned int guest_index, vcpu_id;
    uint32_t iid = info->data;
    struct vcpu *target;

    if ( info->len != sizeof(uint32_t) )
        return IO_ABORT;

    /* A hart block per vCPU, and a page per interrupt file within it. */
    vcpu_id = off / VIMSIC_HART_SIZE;
    guest_index = (off >> IMSIC_MMIO_PAGE_SHIFT) &
                  (BIT(VIMSIC_GUEST_INDEX_BITS, UL) - 1);

    target = domain_vcpu(v->domain, vcpu_id);
    if ( !target )
    {
        /* An MSI addressed to a hart that doesn't exist goes nowhere. */
        gdprintk(XENLOG_DEBUG, "%pd has no vCPU%u, dropping MSI\n",
                 v->domain, vcpu_id);
        return IO_HANDLED;
    }

    /*
     * Only one IMSIC page is emulated per vCPU: a guest is not a hypervisor
     * itself, so it has no guest interrupt files of its own to address.
     * Supporting a non-zero guest index means handling it here.
     */
    BUILD_BUG_ON(VIMSIC_GUEST_INDEX_BITS != 0);
    if ( guest_index )
        return IO_HANDLED;

    /* A write to anything in the page but SETIPNUM_{LE,BE} is ignored. */
    switch ( off & (IMSIC_MMIO_PAGE_SZ - 1) )
    {
    case IMSIC_MMIO_SETIPNUM_LE:
        break;

    case IMSIC_MMIO_SETIPNUM_BE:
        iid = be32_to_cpu(iid);
        break;

    default:
        return IO_HANDLED;
    }

    vcpu_imsic_inject(target, iid);

    return IO_HANDLED;
}

static const struct mmio_handler_ops vimsic_mmio_ops = {
    .read  = vimsic_mmio_read_op,
    .write = vimsic_mmio_write_op,
};

int vimsic_domain_init(struct domain *d)
{
    paddr_t size = VIMSIC_HART_SIZE * d->max_vcpus;

    return register_mmio_handler(d, &vimsic_mmio_ops, GUEST_IMSIC_S_BASE,
                                 size);
}
