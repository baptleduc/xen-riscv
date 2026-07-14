/* SPDX-License-Identifier: GPL-2.0-only */

#include <xen/bitops.h>
#include <xen/cpu.h>
#include <xen/errno.h>
#include <xen/init.h>
#include <xen/sched.h>
#include <xen/sections.h>
#include <xen/spinlock.h>
#include <xen/types.h>

#include <asm/aia.h>
#include <asm/cpufeature.h>
#include <asm/csr.h>
#include <asm/current.h>
#include <asm/imsic.h>
#include <asm/riscv_encoding.h>

struct vgein_ctrl {
    /* The least-significant bits are implemented first, apart from bit 0 */
    unsigned long bmp;
    spinlock_t lock;
    /*
     * Guest interrupt file IDs run from 1 to geilen inclusive (0 means that
     * no guest external interrupt source is selected), and geilen can never
     * exceed BITS_PER_LONG - 1, so indexing this array by the ID directly
     * always fits.
     */
    struct vcpu *owners[BITS_PER_LONG];
    unsigned int geilen;
};

/*
 * VGEIN control structure for each physical CPU to track which VS (guest)
 * interrupt file IDs are in use.
 */
static DEFINE_PER_CPU(struct vgein_ctrl, vgein);

static bool __ro_after_init _aia_usable;

bool aia_usable(void)
{
    return _aia_usable;
}

/*
 * HGEIE and hie are per-hart CSRs, so this has to run on the CPU being
 * initialized.
 */
static int vgein_init(void)
{
    struct vgein_ctrl *vgein = &this_cpu(vgein);

    spin_lock_init(&vgein->lock);

    csr_write(CSR_HGEIE, ~0UL);
    vgein->geilen = flsl(csr_read(CSR_HGEIE) >> 1);
    csr_write(CSR_HGEIE, 0);

    vgein->bmp = 0;

    /*
     * geilen == 0 means the hart has no guest interrupt files at all, and its
     * vCPUs fall back to the IMSIC SW interrupt file. Nothing else to set up
     * for that case, so it isn't an error any more.
     */
    if ( !vgein->geilen )
        return 0;

    /*
     * Enable SGEIs, so that a guest interrupt file marked in HGEIE while
     * its vCPU is descheduled can raise an interrupt to Xen.
     */
    csr_set(CSR_HIE, BIT(IRQ_S_GEXT, UL));

    return 0;
}

static void vgein_deinit(void)
{
    csr_clear(CSR_HIE, BIT(IRQ_S_GEXT, UL));
    csr_write(CSR_HGEIE, 0);
}

static int cf_check cpu_callback(struct notifier_block *nfb,
                                 unsigned long action, void *hcpu)
{
    unsigned int cpu = (unsigned long)hcpu;
    int rc = 0;

    switch ( action )
    {
    case CPU_STARTING:
        rc = vgein_init();
        if ( rc )
            printk(XENLOG_ERR "AIA: failed to init vgein for CPU%u: %d\n",
                   cpu, rc);
        break;

    case CPU_DYING:
        vgein_deinit();
        break;
    }

    return notifier_from_errno(rc);
}

static struct notifier_block cpu_nfb = {
    .notifier_call = cpu_callback,
};

void __init aia_init(void)
{
    int rc;

    if ( !riscv_isa_extension_available(NULL, RISCV_ISA_EXT_ssaia) )
    {
        dprintk(XENLOG_WARNING, "SSAIA isn't present in riscv,isa\n");
        return;
    }

    if ( (rc = vgein_init()) )
    {
        dprintk(XENLOG_ERR, "vgein_init() failed: %d\n", rc);
        return;
    }

    _aia_usable = true;

    register_cpu_notifier(&cpu_nfb);
}

unsigned int vgein_assign(struct vcpu *v)
{
    unsigned int vgein_id;
    struct vgein_ctrl *vgein = &per_cpu(vgein, v->processor);
    unsigned long *bmp = &vgein->bmp;
    unsigned long flags;

    if ( !vgein->geilen )
        return 0;

    spin_lock_irqsave(&vgein->lock, flags);
    /*
     * The vgein_id shouldn't be zero, as it will indicate that no guest
     * external interrupt source is selected for VS-level external interrupts
     * according to RISC-V privileged spec:
     *   Hypervisor Status Register (hstatus) in RISC-V privileged spec:
     *
     *   The VGEIN (Virtual Guest External Interrupt Number) field selects
     *   a guest external interrupt source for VS-level external interrupts.
     *   VGEIN is a WLRL field that must be able to hold values between zero
     *   and the maximum guest external interrupt number (known as GEILEN),
     *   inclusive.
     *   When VGEIN=0, no guest external interrupt source is selected for
     *   VS-level external interrupts.
     *
     * So start to search from bit number 1.
     */
    vgein_id = find_next_zero_bit(bmp, vgein->geilen + 1, 1);

    if ( vgein_id > vgein->geilen )
        vgein_id = 0;
    else
    {
        __set_bit(vgein_id, bmp);
        vgein->owners[vgein_id] = v;
    }

    spin_unlock_irqrestore(&vgein->lock, flags);

#ifdef VGEIN_DEBUG
    gprintk(XENLOG_DEBUG, "%s: %pv: vgein_id(%u), xen_cpu%u_bmp=%#lx\n",
            __func__, v, vgein_id, v->processor, *bmp);
#endif

    return vgein_id;
}

void vgein_release(struct vcpu *v, unsigned int vgein_id, unsigned int cpu)
{
    unsigned long flags;
    struct vgein_ctrl *vgein = &per_cpu(vgein, cpu);

    if ( !vgein_id )
        return;

    spin_lock_irqsave(&vgein->lock, flags);
    if ( !__test_and_clear_bit(vgein_id, &vgein->bmp) )
        ASSERT_UNREACHABLE();
    ASSERT(vgein->owners[vgein_id] == v);
    vgein->owners[vgein_id] = NULL;
    spin_unlock_irqrestore(&vgein->lock, flags);

#ifdef VGEIN_DEBUG
    gprintk(XENLOG_DEBUG, "%s: %pv: vgein_id(%u), xen_cpu%u_bmp=%#lx\n",
            __func__, v, vgein_id, cpu, vgein->bmp);
#endif
}

void hgei_interrupt(void)
{
    unsigned long hgei_mask, flags;
    struct vgein_ctrl *vgein = &this_cpu(vgein);

    hgei_mask = csr_read(CSR_HGEIP);
    hgei_mask &= csr_read(CSR_HGEIE);

    /* Stop observing the files which raised the SGEI. */
    csr_clear(CSR_HGEIE, hgei_mask);

    spin_lock_irqsave(&vgein->lock, flags);

    for_each_set_bit ( guest_file_id, hgei_mask )
    {
        if ( vgein->owners[guest_file_id] )
            vcpu_kick(vgein->owners[guest_file_id]);
    }

    spin_unlock_irqrestore(&vgein->lock, flags);
}

bool vcpu_aia_has_interrupts(const struct vcpu *vcpu, uint64_t mask)
{
    unsigned long seip;

    if ( !aia_usable() )
        return false;

#ifdef CONFIG_RISCV_32
    #error "add support of RISCV32 for vcpu_aia_has_interrups()"
#endif

    seip = vcpu->arch.vsie;
    seip &= (unsigned long)mask;
    seip &= BIT(IRQ_S_EXT, UL);

    if ( !seip )
        return false;

    return imsic_has_interrupt(vcpu);
}

static inline unsigned long aia_hvictl_value(bool ext_irq_pending)
{
    unsigned long hvictl;

    /*
     * HVICTL.IID == 9 and HVICTL.IPRIO == 0 represents
     * no interrupt in HVICTL.
     */

    hvictl = MASK_INSR(IRQ_S_EXT, HVICTL_IID_MASK);
    hvictl |= ext_irq_pending;
    return hvictl;
}

void vcpu_aia_update_hvip(const struct vcpu *v)
{
    if ( !aia_usable() )
        return;

#ifdef CONFIG_RISCV_32
    #error "update hviph"
#endif

    csr_write(CSR_HVICTL, aia_hvictl_value(!!(v->arch.hvip & BIT(IRQ_VS_EXT, UL))));
}

/*
 * Maps a major interrupt number to the bit position of its 8-bit priority
 * field within hviprio1 (0..63) and hviprio2 (64..127). Entries set to -1
 * correspond to interrupts that have no writable priority and always read as
 * zero.
 */
static const int aia_irq2bitpos[] = {
     0,   8,  -1,  -1,  16,  24,  -1,  -1, /* 0 - 7 */
    32,  -1,  -1,  -1,  -1,  40,  48,  56, /* 8 - 15 */
    64,  72,  80,  88,  96, 104, 112, 120, /* 16 - 23 */
    -1,  -1,  -1,  -1,  -1,  -1,  -1,  -1, /* 24 - 31 */
    -1,  -1,  -1,  -1,  -1,  -1,  -1,  -1, /* 32 - 39 */
    -1,  -1,  -1,  -1,  -1,  -1,  -1,  -1, /* 40 - 47 */
    -1,  -1,  -1,  -1,  -1,  -1,  -1,  -1, /* 48 - 55 */
    -1,  -1,  -1,  -1,  -1,  -1,  -1,  -1, /* 56 - 63 */
};

/*
 * @idx selects hviprio1 (0) or hviprio2 (1). On RV32 csr_read64() and
 * csr_write64() take care of their high halves.
 */
static uint64_t hviprio_read(unsigned int idx)
{
    ASSERT(idx <= 1);

    return idx ? csr_read64(HVIPRIO2) : csr_read64(HVIPRIO1);
}

static void hviprio_write(unsigned int idx, uint64_t val)
{
    ASSERT(idx <= 1);

    if ( idx )
        csr_write64(HVIPRIO2, val);
    else
        csr_write64(HVIPRIO1, val);
}

static unsigned char aia_get_iprio8(unsigned int irq)
{
    int bitpos = aia_irq2bitpos[irq];
    unsigned int idx, shift;

    if ( bitpos < 0 )
        return 0;

    idx   = bitpos / 64;
    shift = bitpos % 64;

    return (hviprio_read(idx) >> shift) & TOPI_IPRIO_MASK;
}

static void aia_set_iprio8(unsigned int irq, unsigned char prio)
{
    int bitpos = aia_irq2bitpos[irq];
    unsigned int idx, shift;
    uint64_t hviprio;

    if ( bitpos < 0 )
        return;

    idx   = bitpos / 64;
    shift = bitpos % 64;

    hviprio  = hviprio_read(idx);
    hviprio &= ~((uint64_t)TOPI_IPRIO_MASK << shift);
    hviprio |= (uint64_t)prio << shift;
    hviprio_write(idx, hviprio);
}

static int aia_rmw_iprio(const struct vcpu *v, unsigned int isel,
                         unsigned long *val, unsigned long new_val,
                         unsigned long wr_mask)
{
    unsigned int first_irq, nirqs;
    unsigned long old_val;
    unsigned char prio;

    /*
     * The iprio array is emulated on top of hviprio1/2, which HS-mode can
     * access only while M-mode allows it the AIA state (mstateen0.AIA).
     * Otherwise Xen itself would take an illegal instruction exception.
     */
    if ( !vcpu_can_access_aia_state(v, SMSTATEEN0_AIA) )
        return -EOPNOTSUPP;

    /* On RV64 only the even-numbered iprio registers exist. */
    if ( !IS_ENABLED(CONFIG_RISCV_32) && (isel & 0x1) )
        return -EINVAL;

    nirqs = BITS_PER_LONG / TOPI_IPRIO_BITS;
    first_irq = (isel - ISELECT_IPRIO0) * IPRIO_IRQS_PER_REG32;

    old_val = 0;
    for ( unsigned int i = 0; i < nirqs; i++ )
    {
        prio = aia_get_iprio8(first_irq + i);
        old_val |= (unsigned long)prio << (TOPI_IPRIO_BITS * i);
    }

    if ( val )
        *val = old_val;

    if ( wr_mask )
    {
        new_val = (old_val & ~wr_mask) | (new_val & wr_mask);
        for ( unsigned int i = 0; i < nirqs; i++ )
        {
            prio = (new_val >> (TOPI_IPRIO_BITS * i)) & TOPI_IPRIO_MASK;
            aia_set_iprio8(first_irq + i, prio);
        }
    }

    return 0;
}

int cf_check vcpu_aia_rmw_ireg(struct vcpu *v, unsigned int csr_num,
                               unsigned long *val, unsigned long new_val,
                               unsigned long wr_mask)
{
    unsigned int isel;

    if ( !aia_usable() )
        return -EOPNOTSUPP;

    isel = csr_read(CSR_VSISELECT) & ISELECT_MASK;

    if ( isel >= ISELECT_IPRIO0 && isel <= ISELECT_IPRIO15 )
        return aia_rmw_iprio(v, isel, val, new_val, wr_mask);

    if ( isel >= ISELECT_IMSIC_FIRST && isel <= ISELECT_IMSIC_LAST )
        return vcpu_imsic_rmw(v, isel, val, new_val, wr_mask);

    return -EINVAL;
}

int cf_check vcpu_aia_rmw_topei(struct vcpu *v, unsigned int csr_num,
                                unsigned long *val, unsigned long new_val,
                                unsigned long wr_mask)
{
    if ( !aia_usable() )
        return -EOPNOTSUPP;

    return vcpu_imsic_rmw(v, IMSIC_TOPEI, val, new_val, wr_mask);
}
