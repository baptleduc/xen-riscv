/* SPDX-License-Identifier: GPL-2.0-only */

#include <xen/cpumask.h>
#include <xen/init.h>
#include <xen/mm.h>
#include <xen/sections.h>
#include <xen/sched.h>
#include <xen/smp.h>
#include <xen/vmap.h>

#include <asm/bitops.h>
#include <asm/cpufeature.h>
#include <asm/csr.h>
#include <asm/riscv_encoding.h>
#include <asm/setup.h>
#include <asm/vtimer.h>

struct csr_masks __ro_after_init csr_masks;

#define HEDELEG_DEFAULT (BIT(CAUSE_MISALIGNED_FETCH, U) | \
                         BIT(CAUSE_FETCH_ACCESS, U) | \
                         BIT(CAUSE_ILLEGAL_INSTRUCTION, U) | \
                         BIT(CAUSE_BREAKPOINT, U) | \
                         BIT(CAUSE_MISALIGNED_LOAD, U) | \
                         BIT(CAUSE_LOAD_ACCESS, U) | \
                         BIT(CAUSE_MISALIGNED_STORE, U) | \
                         BIT(CAUSE_STORE_ACCESS, U) | \
                         BIT(CAUSE_USER_ECALL, U) | \
                         BIT(CAUSE_FETCH_PAGE_FAULT, U) | \
                         BIT(CAUSE_LOAD_PAGE_FAULT, U) | \
                         BIT(CAUSE_STORE_PAGE_FAULT, U))

#define HIDELEG_DEFAULT (MIP_VSSIP | MIP_VSTIP | MIP_VSEIP)

static void vcpu_csr_init(struct vcpu *v)
{
    v->arch.hedeleg = HEDELEG_DEFAULT & csr_masks.hedeleg;

    vcpu_guest_cpu_user_regs(v)->hstatus = HSTATUS_SPV | HSTATUS_SPVP;

    v->arch.hideleg = HIDELEG_DEFAULT & csr_masks.hideleg;

    /*
     * VS should access only the time counter directly.
     * Everything else should trap.
     */
    v->arch.hcounteren = HCOUNTEREN_TM;

    if ( riscv_isa_extension_available(NULL, RISCV_ISA_EXT_svpbmt) )
        v->arch.henvcfg = ENVCFG_PBMTE & csr_masks.henvcfg;

    if ( riscv_isa_extension_available(NULL, RISCV_ISA_EXT_smstateen) )
    {
        register_t hstateen0 = 0;

        if ( riscv_isa_extension_available(NULL, RISCV_ISA_EXT_ssaia) )
            /*
             * If the hypervisor extension is implemented, the same three
             * bits are defined also in hypervisor CSR hstateen0 but concern
             * only the state potentially accessible to a virtual machine
             * executing in privilege modes VS and VU:
             *      bit 60 CSRs siselect and sireg (really vsiselect and
             *             vsireg)
             *      bit 59 CSRs siph and sieh (RV32 only) and stopi (really
             *             vsiph, vsieh, and vstopi)
             *      bit 58 all state of IMSIC guest interrupt files, including
             *             CSR stopei (really vstopei)
             * If one of these bits is zero in hstateen0, and the same bit is
             * one in mstateen0, then an attempt to access the corresponding
             * state from VS or VU-mode raises a virtual instruction exception.
             */
            hstateen0 = SMSTATEEN0_AIA | SMSTATEEN0_IMSIC | SMSTATEEN0_SVSLCT;

        /* Allow guest to access CSR_ENVCFG */
        hstateen0 |= SMSTATEEN0_HSENVCFG;

        v->arch.hstateen0 = hstateen0 & csr_masks.hstateen0;
    }
}

static void continue_new_vcpu(struct vcpu *prev)
{
    BUG_ON("unimplemented\n");
}

static void __init __maybe_unused build_assertions(void)
{
    /*
     * Enforce the requirement documented in struct cpu_info that
     * guest_cpu_user_regs must be the first field.
     */
    BUILD_BUG_ON(offsetof(struct cpu_info, guest_cpu_user_regs) != 0);
}

int arch_vcpu_create(struct vcpu *v)
{
    int rc = 0;
    void *stack = vzalloc(STACK_SIZE);

    if ( !stack )
        return -ENOMEM;

    v->arch.cpu_info = stack + STACK_SIZE - sizeof(struct cpu_info);

    v->arch.xen_saved_context.sp = (register_t)v->arch.cpu_info;
    v->arch.xen_saved_context.ra = (register_t)continue_new_vcpu;

    /* Idle VCPUs don't need the rest of this setup */
    if ( is_idle_vcpu(v) )
        return rc;

    vcpu_csr_init(v);

    if ( (rc = vcpu_vtimer_init(v)) )
        goto fail;

    /*
     * As interrupt controller (IC) is not yet implemented,
     * return an error.
     *
     * TODO: Drop this once IC is implemented.
     */
    rc = -EOPNOTSUPP;
    goto fail;

    return rc;

 fail:
    arch_vcpu_destroy(v);
    return rc;
}

void arch_vcpu_destroy(struct vcpu *v)
{
    vcpu_timer_destroy();

    vfree((void *)&v->arch.cpu_info[1] - STACK_SIZE);
}

int vcpu_set_interrupt(struct vcpu *v, unsigned int irq)
{
    /* We only allow VS-mode software, timer, and external interrupts */
    if ( irq != IRQ_VS_SOFT &&
         irq != IRQ_VS_TIMER &&
         irq != IRQ_VS_EXT )
        return -EINVAL;

    set_bit(irq, v->arch.irqs_pending);
    /*
     * The counterpart of this barrier is the one encoded implicitly in xchg()
     * which is used in consumer part (vcpu_flush_interrupts()).
     */
    smp_wmb();
    set_bit(irq, v->arch.irqs_pending_mask);

    if ( !test_and_set_bit(irq, v->arch.irqs_pending_mask) )
      vcpu_kick(v);

    return 0;
}

int vcpu_unset_interrupt(struct vcpu *v, unsigned int irq)
{
    /* We only allow VS-mode software, timer, external interrupts */
    if ( irq != IRQ_VS_SOFT &&
         irq != IRQ_VS_TIMER &&
         irq != IRQ_VS_EXT )
        return -EINVAL;

    clear_bit(irq, v->arch.irqs_pending);
    /*
     * The counterpart of this barrier is the one encoded implicitly in xchg()
     * which is used in consumer part (vcpu_flush_interrupts()).
     */
    smp_wmb();
    set_bit(irq, v->arch.irqs_pending_mask);

    return 0;
}

void vcpu_sync_interrupts(struct vcpu *v)
{
    unsigned long hvip;

    /* Read current HVIP and VSIE CSRs */
    v->arch.vsie = csr_read(CSR_VSIE);

    /* Sync-up HVIP.VSSIP bit changes done by Guest */
    hvip = csr_read(CSR_HVIP);
    if ( ((v->arch.hvip ^ hvip) & BIT(IRQ_VS_SOFT, UL)) &&
         !test_and_set_bit(IRQ_VS_SOFT, &v->arch.irqs_pending_mask) )
    {
        if ( hvip & BIT(IRQ_VS_SOFT, UL) )
            set_bit(IRQ_VS_SOFT, &v->arch.irqs_pending);
        else
            clear_bit(IRQ_VS_SOFT, &v->arch.irqs_pending);
    }

    /*
     * Sync-up AIA high interrupts.
     *
     * It is necessary to do only for CONFIG_RISCV_32 which isn't supported
     * now.
     */
#ifdef CONFIG_RISCV_32
#   error "Update v->arch.vsieh"
#endif
}

static void vcpu_update_hvip(const struct vcpu *v)
{
    csr_write(CSR_HVIP, v->arch.hvip);
}

void vcpu_flush_interrupts(struct vcpu *v)
{
    if ( ACCESS_ONCE(v->arch.irqs_pending_mask[0]) )
    {
        register_t *hvip = &v->arch.hvip;

        unsigned long mask = xchg(&v->arch.irqs_pending_mask[0], 0UL);
        unsigned long val = ACCESS_ONCE(v->arch.irqs_pending[0]) & mask;

        *hvip &= ~mask;
        *hvip |= val;

        vcpu_update_hvip(v);
    }

/*
 * Flush AIA high interrupts.
 *
 * It is necessary to do only for CONFIG_RISCV_32 which isn't
 * supported now.
 */
#ifdef CONFIG_RISCV_32
#   error "Update v->arch.hviph"
#endif
}

void vcpu_kick(struct vcpu *v)
{
    bool running = v->is_running;

    vcpu_unblock(v);
    if ( running && v != current )
    {
        perfc_incr(vcpu_kick);
        smp_send_event_check_mask(cpumask_of(v->processor));
    }
}

void sync_local_execstate(void)
{
    /* Nothing to do -- no lazy switching */
}

void sync_vcpu_execstate(struct vcpu *v)
{
    /* Nothing to do -- no lazy switching */
}
