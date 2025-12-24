/* SPDX-License-Identifier: GPL-2.0-only */

#include <xen/cpumask.h>
#include <xen/mm.h>
#include <xen/sched.h>
#include <xen/smp.h>

#include <asm/bitops.h>
#include <asm/cpufeature.h>
#include <asm/csr.h>
#include <asm/riscv_encoding.h>
#include <asm/system.h>
#include <asm/vtimer.h>

static void vcpu_csr_init(struct vcpu *v)
{
    unsigned long hedeleg, hideleg, hstatus;

    hedeleg = 0;
    hedeleg |= (1U << CAUSE_MISALIGNED_FETCH);
    hedeleg |= (1U << CAUSE_FETCH_ACCESS);
    hedeleg |= (1U << CAUSE_ILLEGAL_INSTRUCTION);
    hedeleg |= (1U << CAUSE_MISALIGNED_LOAD);
    hedeleg |= (1U << CAUSE_LOAD_ACCESS);
    hedeleg |= (1U << CAUSE_MISALIGNED_STORE);
    hedeleg |= (1U << CAUSE_STORE_ACCESS);
    hedeleg |= (1U << CAUSE_BREAKPOINT);
    hedeleg |= (1U << CAUSE_USER_ECALL);
    hedeleg |= (1U << CAUSE_FETCH_PAGE_FAULT);
    hedeleg |= (1U << CAUSE_LOAD_PAGE_FAULT);
    hedeleg |= (1U << CAUSE_STORE_PAGE_FAULT);
    v->arch.hedeleg = hedeleg;

    hstatus = HSTATUS_SPV | HSTATUS_SPVP;
    v->arch.hstatus = hstatus;

    hideleg = MIP_VSTIP |  MIP_VSEIP | MIP_VSSIP;
    v->arch.hideleg = hideleg;

    /*
     * VS should access only the time counter directly.
     * Everything else should trap.
     */
    v->arch.hcounteren |= HCOUNTEREN_TM;

    if ( riscv_isa_extension_available(NULL, RISCV_ISA_EXT_svpbmt) )
        v->arch.henvcfg |= ENVCFG_PBMTE;

    if ( riscv_isa_extension_available(NULL, RISCV_ISA_EXT_smstateen) )
    {
        /*
         * If the hypervisor extension is implemented, the same three bitsare
         * defined also in hypervisor CSR hstateen0 but concern only the state
         * potentially accessible to a virtual machine executing in privilege
         * modes VS and VU:
         *      bit 60 CSRs siselect and sireg (really vsiselect and vsireg)
         *      bit 59 CSRs siph and sieh (RV32 only) and stopi (really vsiph,
         *             vsieh, and vstopi)
         *      bit 58 all state of IMSIC guest interrupt files, including CSR
         *             stopei (really vstopei)
         * If one of these bits is zero in hstateen0, and the same bit is one
         * in mstateen0, then an attempt to access the corresponding state from
         * VS or VU-mode raises a virtual instruction exception.
        */
        v->arch.hstateen0 = SMSTATEEN0_AIA | SMSTATEEN0_IMSIC | SMSTATEEN0_SVSLCT;

        /* Allow guest to access CSR_ENVCFG */
        v->arch.hstateen0 |= SMSTATEEN0_HSENVCFG;
    }
}

static void continue_new_vcpu(struct vcpu *prev)
{
    BUG_ON("unimplemented\n");
}

int arch_vcpu_create(struct vcpu *v)
{
    int rc = 0;

    BUILD_BUG_ON(sizeof(struct cpu_info) > STACK_SIZE);

    v->arch.stack = alloc_xenheap_pages(STACK_ORDER, MEMF_node(vcpu_to_node(v)));
    if ( !v->arch.stack )
        return -ENOMEM;

    v->arch.cpu_info = (struct cpu_info *)(v->arch.stack
                                           + STACK_SIZE
                                           - sizeof(struct cpu_info));
    memset(v->arch.cpu_info, 0, sizeof(*v->arch.cpu_info));

    v->arch.xen_saved_context.sp = (register_t)v->arch.cpu_info;
    v->arch.xen_saved_context.ra = (register_t)continue_new_vcpu;

    printk("Create vCPU with sp=%#lx, pc=%#lx, cpu_info(%#lx)\n",
           v->arch.xen_saved_context.sp, v->arch.xen_saved_context.ra,
           (unsigned long)v->arch.cpu_info);

    vcpu_csr_init(v);

    /* Idle VCPUs don't need the rest of this setup */
    if ( is_idle_vcpu(v) )
        return rc;

    bitmap_zero(v->arch.irqs_pending, RISCV_VCPU_NR_IRQS);
    bitmap_zero(v->arch.irqs_pending_mask, RISCV_VCPU_NR_IRQS);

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
    free_xenheap_pages(v->arch.stack, STACK_ORDER);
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
    /*
     * We don't support lazy switching.
     *
     * However the context may have been saved from a remote pCPU so we
     * need a barrier to ensure it is observed before continuing.
     *
     * Per vcpu_context_saved(), the context can be observed when
     * v->is_running is false (the caller should check it before calling
     * this function).
     *
     * Note this is a full barrier to also prevent update of the context
     * to happen before it was observed.
     */
    smp_mb();
}

int vcpu_set_interrupt(struct vcpu *v, const unsigned int irq)
{
    /*
     * We only allow VS-mode software, timer, and external
     * interrupts when irq is one of the local interrupts
     * defined by RISC-V privilege specification.
     */
    if ( irq < IRQ_LOCAL_MAX &&
         irq != IRQ_VS_SOFT &&
         irq != IRQ_VS_TIMER &&
         irq != IRQ_VS_EXT )
        return -EINVAL;

    set_bit(irq, v->arch.irqs_pending);
    smp_mb__before_atomic();
    set_bit(irq, v->arch.irqs_pending_mask);

    vcpu_kick(v);

    return 0;
}

int vcpu_unset_interrupt(struct vcpu *v, const unsigned int irq)
{
    /*
     * We only allow VS-mode software, timer, external
     * interrupts when irq is one of the local interrupts
     * defined by RISC-V privilege specification.
     */
    if ( irq < IRQ_LOCAL_MAX &&
         irq != IRQ_VS_SOFT &&
         irq != IRQ_VS_TIMER &&
         irq != IRQ_VS_EXT )
        return -EINVAL;

    clear_bit(irq, v->arch.irqs_pending);
    smp_mb__before_atomic();
    set_bit(irq, v->arch.irqs_pending_mask);

    return 0;
}
