/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Copyright (C) 2023 Vates
 *
 * RISC-V Trap handlers
 */

#include "asm/system.h"
#include "xen/kernel.h"
#include <xen/bug.h>
#include <xen/errno.h>
#include <xen/lib.h>
#include <xen/nospec.h>
#include <xen/sched.h>
#include <xen/softirq.h>
#include <xen/hypercall.h>

#include <asm/cpufeature.h>
#include <asm/csr.h>
#include <asm/early_printk.h>
#include <asm/event.h>
#include <asm/guest_access.h>
#include <asm/plic.h>
#include <asm/processor.h>
#include <asm/riscv_encoding.h>
#include <asm/sbi.h>
#include <asm/setup.h>
#include <asm/traps.h>
#include <asm/vplic.h>
#include <asm/vtimer.h>
#include <asm/vsbi.h>
#include <asm/vsbi_uart.h>

#define cast_to_bug_frame(addr) \
    (const struct bug_frame *)(addr)

static const unsigned int hypercall_args[] = hypercall_args_riscv;
/*
 * Initialize the trap handling.
 *
 * The function is called after MMU is enabled.
 */
void trap_init(void)
{
    /*
     * When the MMU is off, addr varialbe will be a physical address otherwise
     * it would be a virtual address.
     *
     * It will work fine as:
     *  - access to addr is PC-relative.
     *  - -nopie is used. -nopie really suppresses the compiler emitting
     *    code going through .got (which then indeed would mean using absolute
     *    addresses).
     */
    unsigned long addr = (unsigned long)&handle_trap;

    csr_write(CSR_STVEC, addr);
    csr_set(CSR_SIE, MIP_SSIP);
}

static const char *decode_trap_cause(unsigned long cause)
{
    static const char *const trap_causes[] = {
        [CAUSE_MISALIGNED_FETCH] = "Instruction Address Misaligned",
        [CAUSE_FETCH_ACCESS] = "Instruction Access Fault",
        [CAUSE_ILLEGAL_INSTRUCTION] = "Illegal Instruction",
        [CAUSE_BREAKPOINT] = "Breakpoint",
        [CAUSE_MISALIGNED_LOAD] = "Load Address Misaligned",
        [CAUSE_LOAD_ACCESS] = "Load Access Fault",
        [CAUSE_MISALIGNED_STORE] = "Store/AMO Address Misaligned",
        [CAUSE_STORE_ACCESS] = "Store/AMO Access Fault",
        [CAUSE_USER_ECALL] = "Environment Call from U-Mode",
        [CAUSE_SUPERVISOR_ECALL] = "Environment Call from S-Mode",
        [CAUSE_MACHINE_ECALL] = "Environment Call from M-Mode",
        [CAUSE_FETCH_PAGE_FAULT] = "Instruction Page Fault",
        [CAUSE_LOAD_PAGE_FAULT] = "Load Page Fault",
        [CAUSE_STORE_PAGE_FAULT] = "Store/AMO Page Fault",
        [CAUSE_FETCH_GUEST_PAGE_FAULT] = "Instruction Guest Page Fault",
        [CAUSE_LOAD_GUEST_PAGE_FAULT] = "Load Guest Page Fault",
        [CAUSE_VIRTUAL_INST_FAULT] = "Virtualized Instruction Fault",
        [CAUSE_STORE_GUEST_PAGE_FAULT] = "Guest Store/AMO Page Fault",
    };

    const char *res = cause < ARRAY_SIZE(trap_causes)
                      ? array_access_nospec(trap_causes, cause)
                      : NULL;

    return res ?: "UNKNOWN";
}

static const char *decode_reserved_interrupt_cause(unsigned long irq_cause)
{
    switch ( irq_cause )
    {
    case IRQ_M_SOFT:
        return "M-mode Software Interrupt";
    case IRQ_M_TIMER:
        return "M-mode Timer Interrupt";
    case IRQ_M_EXT:
        return "M-mode External Interrupt";
    default:
        return "UNKNOWN IRQ type";
    }
}

static const char *decode_interrupt_cause(unsigned long cause)
{
    unsigned long irq_cause = cause & ~CAUSE_IRQ_FLAG;

    switch ( irq_cause )
    {
    case IRQ_S_SOFT:
        return "Supervisor Software Interrupt";
    case IRQ_S_TIMER:
        return "Supervisor Timer Interrupt";
    case IRQ_S_EXT:
        return "Supervisor External Interrupt";
    default:
        return decode_reserved_interrupt_cause(irq_cause);
    }
}

static const char *decode_cause(unsigned long cause)
{
    if ( cause & CAUSE_IRQ_FLAG )
        return decode_interrupt_cause(cause);

    return decode_trap_cause(cause);
}


/*
 * TODO: change early_printk's function to early_printk with format
 *       when s(n)printf() will be added.
 *
 * Probably the TODO won't be needed as generic do_bug_frame()
 * has been introduced and current implementation will be replaced
 * with generic one when panic(), printk() and find_text_region()
 * (virtual memory?) will be ready/merged
 */
int do_bug_frame(const struct cpu_user_regs *regs, vaddr_t pc)
{
    const struct bug_frame *start, *end;
    const struct bug_frame *bug = NULL;
    unsigned int id = 0;
    const char *filename, *predicate;
    int lineno;

    static const struct bug_frame* bug_frames[] = {
        &__start_bug_frames[0],
        &__stop_bug_frames_0[0],
        &__stop_bug_frames_1[0],
        &__stop_bug_frames_2[0],
        &__stop_bug_frames_3[0],
    };

    for ( id = 0; id < BUGFRAME_NR; id++ )
    {
        start = cast_to_bug_frame(bug_frames[id]);
        end   = cast_to_bug_frame(bug_frames[id + 1]);

        while ( start != end )
        {
            if ( (vaddr_t)bug_loc(start) == pc )
            {
                bug = start;
                goto found;
            }

            start++;
        }
    }

 found:
    if ( bug == NULL )
        return -ENOENT;

    if ( id == BUGFRAME_run_fn )
    {
        void (*fn)(const struct cpu_user_regs *) = bug_ptr(bug);

        fn(regs);

        goto end;
    }

    /* WARN, BUG or ASSERT: decode the filename pointer and line number. */
    filename = bug_ptr(bug);
    lineno = bug_line(bug);

    switch ( id )
    {
    case BUGFRAME_warn:
        printk("Xen WARN at %s:%d\n", filename, lineno);

        show_execution_state(regs);

        goto end;

    case BUGFRAME_bug:
        printk("Xen BUG at %s:%d\n", filename, lineno);

        show_execution_state(regs);

        printk("change wait_for_interrupt to panic() when common is available\n");
        die();

    case BUGFRAME_assert:
        /* ASSERT: decode the predicate string pointer. */
        predicate = bug_msg(bug);

        printk("Assertion %s failed at %s:%d\n", predicate, filename, lineno);

        show_execution_state(regs);

        printk("change wait_for_interrupt to panic() when common is available\n");
        die();
    }

    return -EINVAL;

 end:
    return 0;
}

static bool is_valid_bugaddr(uint32_t insn)
{
    return insn == BUG_INSN_32 ||
           (insn & COMPRESSED_INSN_MASK) == BUG_INSN_16;
}

static uint32_t read_instr(unsigned long pc)
{
    uint16_t instr16 = *(uint16_t *)pc;

    if ( GET_INSN_LENGTH(instr16) == 2 )
        return (uint32_t)instr16;
    else
        return *(uint32_t *)pc;
}

void context_save_csrs(struct vcpu *vcpu)
{
    vcpu->arch.hstatus = csr_read(CSR_HSTATUS);
    vcpu->arch.hedeleg = csr_read(CSR_HEDELEG);
    vcpu->arch.hideleg = csr_read(CSR_HIDELEG);
    vcpu->arch.hvip = csr_read(CSR_HVIP);
    vcpu->arch.hip = csr_read(CSR_HIP);
    vcpu->arch.hie = csr_read(CSR_HIE);
    vcpu->arch.hgeie = csr_read(CSR_HGEIE);
    vcpu->arch.henvcfg = csr_read(CSR_HENVCFG);
    vcpu->arch.hcounteren = csr_read(CSR_HCOUNTEREN);
    vcpu->arch.htimedelta = csr_read(CSR_HTIMEDELTA);
    vcpu->arch.htval = csr_read(CSR_HTVAL);
    vcpu->arch.htinst = csr_read(CSR_HTINST);
    vcpu->arch.hgatp = csr_read(CSR_HGATP);
    vcpu->arch.hvien = csr_read(CSR_HVIEN);
    if ( riscv_isa_extension_available(NULL, SMSTATEEN) )
        vcpu->arch.hstateen0 = csr_read(CSR_HSTATEEN0);
#ifdef CONFIG_32BIT
    vcpu->arch.henvcfgh = csr_read(CSR_HENVCFGH);
    vcpu->arch.htimedeltah = csr_read(CSR_HTIMEDELTAH);
#endif

    vcpu->arch.vsstatus = csr_read(CSR_VSSTATUS);
    vcpu->arch.vsip = csr_read(CSR_VSIP);
    vcpu->arch.vsie = csr_read(CSR_VSIE);
    vcpu->arch.vstvec = csr_read(CSR_VSTVEC);
    vcpu->arch.vsscratch = csr_read(CSR_VSSCRATCH);
    vcpu->arch.vscause = csr_read(CSR_VSCAUSE);
    vcpu->arch.vstval = csr_read(CSR_VSTVAL);
    vcpu->arch.vsatp = csr_read(CSR_VSATP);
}

/*
 * Actions that needs to be done after entering the hypervisor from the
 * guest and before we handle any request.
 */
void enter_hypervisor_from_guest(void)
{
    context_save_csrs(current);
    vcpu_update_evtchn_irq(current);
}

// static void stay_in_hypervisor(void)
// {
//     local_irq_disable();

//     /* Unset SPV in hstatus */
//     csr_clear(CSR_HSTATUS, HSTATUS_SPV);
// }

static void dump_general_regs(const struct cpu_user_regs *regs)
{
    printk("GPRs\n");
#define X(regs, name, delim) \
    printk("%-4s: %016lx" delim, #name, (regs)->name)

    X(regs, ra, " "); X(regs, sp, "\n");
    X(regs, gp, " "); X(regs, tp, "\n");
    X(regs, t0, " "); X(regs, t1, "\n");
    X(regs, t2, " "); X(regs, s0, "\n");
    X(regs, s1, " "); X(regs, a0, "\n");
    X(regs, a1, " "); X(regs, a2, "\n");
    X(regs, a3, " "); X(regs, a4, "\n");
    X(regs, a5, " "); X(regs, a6, "\n");
    X(regs, a7, " "); X(regs, s2, "\n");
    X(regs, s3, " "); X(regs, s4, "\n");
    X(regs, s5, " "); X(regs, s6, "\n");
    X(regs, s7, " "); X(regs, s8, "\n");
    X(regs, s9, " "); X(regs, s10, "\n");
    X(regs, s11, " "); X(regs, t3, "\n");
    X(regs, t4, " "); X(regs, t5, "\n");
    X(regs, t6, "\n");

#undef X
}

static void dump_csrs(const char *ctx)
{
    unsigned long v;
    unsigned long hstatus;
    bool gva;

#define X(name, csr, fmt, ...) \
    v = csr_read(csr); \
    printk("%-10s: %016lx" fmt, #name, v, ##__VA_ARGS__)

    printk("Hypervisor CSRs\n");
    X(htval, CSR_HTVAL, " ");  X(htinst, CSR_HTINST, "\n");
    X(hedeleg, CSR_HEDELEG, " "); X(hideleg, CSR_HIDELEG, "\n");
    X(hstatus, CSR_HSTATUS, " [%s%s%s%s%s%s ]\n",
      (v & HSTATUS_VTSR) ? " VTSR" : "",
      (v & HSTATUS_VTVM) ? " VTVM" : "",
      (v & HSTATUS_HU)   ? " HU"   : "",
      (v & HSTATUS_SPVP) ? " SPVP" : "",
      (v & HSTATUS_SPV)  ? " SPV"  : "",
      (v & HSTATUS_GVA)  ? " GVA"  : "");
    hstatus = v;
    gva = !!(hstatus & HSTATUS_GVA);

    X(hgatp, CSR_HGATP, "\n");
    X(henvcfg, CSR_HENVCFG, "\n");
    X(hvip, CSR_HVIP, "\n");
    if (riscv_isa_extension_available(NULL, SMSTATEEN)){
        X(hstateen0, CSR_HSTATEEN0, "\n");
    }

    printk("\nSupervisor CSRs\n");
    X(stvec, CSR_STVEC, "\n");
    X(satp, CSR_SATP, "\n");
    X(sepc, CSR_SEPC, "\n");
    X(stval, CSR_STVAL, "%s\n", gva ? " (guest virtual address)" : "");
    X(scause, CSR_SCAUSE, " %s[%s]\n", ctx ? ctx : "", decode_cause(v));
    X(status, CSR_SSTATUS, "\n");
    X(sie, CSR_SIE, "\n");

    printk("\nVirtual Supervisor CSRs\n");
    X(vstvec, CSR_VSTVEC, "\n");
    X(vsatp, CSR_VSATP, "\n");
    X(vsepc, CSR_VSEPC, "\n");
    X(vstval, CSR_VSTVAL, "\n");
    X(vscause, CSR_VSCAUSE, " [%s]\n", decode_cause(v));
    X(vsstatus, CSR_VSSTATUS, "\n");
    X(vssie, CSR_VSIE, "\n");

#undef X
}

static void do_unexpected_trap(const char *ctx, const struct cpu_user_regs *regs)
{
    dump_csrs(ctx);
    dump_general_regs(regs);

    die();
}

void context_restore_csrs(struct vcpu *vcpu)
{
    csr_write(CSR_HSTATUS, vcpu->arch.hstatus);
    csr_write(CSR_HEDELEG, vcpu->arch.hedeleg);
    csr_write(CSR_HIDELEG, vcpu->arch.hideleg); 
    csr_write(CSR_HVIEN, vcpu->arch.hvien);
    csr_write(CSR_HVIP, read_atomic(&vcpu->arch.hvip));
    /*
     * HIP is not restored: its writable bits (VSSIP, VSTIP) are aliases of
     * HVIP, already written above. Writing HIP with a stale saved value would
     * clear HVIP.VSSIP and suppress pending virtual interrupts.
     */
    csr_write(CSR_HIE, vcpu->arch.hie);
    csr_write(CSR_HGEIE, vcpu->arch.hgeie);
    csr_write(CSR_HENVCFG, vcpu->arch.henvcfg);
    csr_write(CSR_HCOUNTEREN, vcpu->arch.hcounteren);
    csr_write(CSR_HTIMEDELTA, vcpu->arch.htimedelta);
    csr_write(CSR_HTVAL, vcpu->arch.htval);
    csr_write(CSR_HTINST, vcpu->arch.htinst);
    csr_write(CSR_HGATP, vcpu->arch.hgatp);
    if ( riscv_isa_extension_available(NULL, SMSTATEEN) )
        csr_write(CSR_HSTATEEN0, vcpu->arch.hstateen0);
#ifdef CONFIG_32BIT
    csr_write(CSR_HENVCFGH, vcpu->arch.henvcfgh);
    csr_write(CSR_HTIMEDELTAH, vcpu->arch.htimedeltah);
#endif

    csr_write(CSR_VSSTATUS, vcpu->arch.vsstatus);
    /*
     * VSIP is not restored: it is a read-only derived view of HVIP and HIP.
     * Writing VSIP.SSIP from HS-mode writes through to HVIP.VSSIP, so
     * restoring a stale saved value would clear the virtual interrupt we just
     * injected via HVIP.
     */
    csr_write(CSR_VSIE, vcpu->arch.vsie);
    csr_write(CSR_VSTVEC, vcpu->arch.vstvec);
    csr_write(CSR_VSSCRATCH, vcpu->arch.vsscratch);
    csr_write(CSR_VSCAUSE, vcpu->arch.vscause);
    csr_write(CSR_VSTVAL, vcpu->arch.vstval);
    csr_write(CSR_VSATP, vcpu->arch.vsatp);
}

static void check_for_pcpu_work(void)
{
    ASSERT(!local_irq_is_enabled());

    while ( softirq_pending(smp_processor_id()) )
    {
        local_irq_enable();
        do_softirq();
        local_irq_disable();
    }
}

/*
 * Actions that needs to be done before entering the guest. This is the
 * last thing executed before the guest context is fully restored.
 */
void leave_hypervisor_to_guest(void)
{
    local_irq_disable();

    check_for_pcpu_work();

    context_restore_csrs(current);
}

void timer_interrupt(unsigned long cause, struct cpu_user_regs *regs)
{
    /* Disable the timer to avoid more interrupts */
    csr_clear(CSR_SIE, 1ul << IRQ_S_TIMER);

    /* Signal the generic timer code to do its work */
    raise_softirq(TIMER_SOFTIRQ);
}

// static inline void riscv_cpuid_to_hartid_mask(const struct cpumask *in,
// 					      struct cpumask *out)
// {
// 	cpumask_clear(out);
// 	cpumask_set_cpu(0, out);
// }

static inline void advance_pc(struct cpu_user_regs *regs, int step)
{
    regs->sepc += step;
}

static inline unsigned long get_faulting_gpa(void)
{
    return (csr_read(CSR_HTVAL) << 2) | (csr_read(CSR_STVAL) & 0x3);
}

static int emulate_load(struct vcpu *vcpu, unsigned long fault_addr,
                        unsigned long htinst)
{
    uint32_t data32;
    int rc;
	unsigned long insn;
	int shift = 0, len = 0, insn_len = 0;
	struct riscv_trap utrap = { 0 };
    struct vgic *vgic = vcpu->arch.vgic;

	/* Determine trapped instruction */
	if (htinst & 0x1) {
		/*
		 * Bit[0] == 1 implies trapped instruction value is
		 * transformed instruction or custom instruction.
		 */
		insn = htinst | INSN_16BIT_MASK;
		insn_len = (htinst & BIT(1, UL)) ? INSN_LEN(insn) : 2;
	} else {
		/*
		 * Bit[0] == 0 implies trapped instruction value is
		 * zero or special value.
		 */
		insn = riscv_vcpu_unpriv_read(vcpu, true, guest_cpu_user_regs()->sepc,
                                      &utrap);
		if (utrap.scause) {
			/* Redirect trap if we failed to read instruction */
			utrap.sepc = guest_cpu_user_regs()->sepc;
            printk("TODO: we failed to read the trapped insns, "
                   "so redirect trap to guest\n");
			return 1;
		}
		insn_len = INSN_LEN(insn);
	}

	/* Decode length of MMIO and shift */
	if ((insn & INSN_MASK_LW) == INSN_MATCH_LW) {
		len = 4;
		shift = 8 * (sizeof(unsigned long) - len);
	} else if ((insn & INSN_MASK_LB) == INSN_MATCH_LB) {
		len = 1;
		shift = 8 * (sizeof(unsigned long) - len);
	} else if ((insn & INSN_MASK_LBU) == INSN_MATCH_LBU) {
		len = 1;
		shift = 8 * (sizeof(unsigned long) - len);
#ifdef CONFIG_64BIT
	} else if ((insn & INSN_MASK_LD) == INSN_MATCH_LD) {
		len = 8;
		shift = 8 * (sizeof(unsigned long) - len);
	} else if ((insn & INSN_MASK_LWU) == INSN_MATCH_LWU) {
		len = 4;
#endif
	} else if ((insn & INSN_MASK_LH) == INSN_MATCH_LH) {
		len = 2;
		shift = 8 * (sizeof(unsigned long) - len);
	} else if ((insn & INSN_MASK_LHU) == INSN_MATCH_LHU) {
		len = 2;
#ifdef CONFIG_64BIT
	} else if ((insn & INSN_MASK_C_LD) == INSN_MATCH_C_LD) {
		len = 8;
		shift = 8 * (sizeof(unsigned long) - len);
		insn = RVC_RS2S(insn) << SH_RD;
	} else if ((insn & INSN_MASK_C_LDSP) == INSN_MATCH_C_LDSP &&
		   ((insn >> SH_RD) & 0x1f)) {
		len = 8;
		shift = 8 * (sizeof(unsigned long) - len);
#endif
	} else if ((insn & INSN_MASK_C_LW) == INSN_MATCH_C_LW) {
		len = 4;
		shift = 8 * (sizeof(unsigned long) - len);
		insn = RVC_RS2S(insn) << SH_RD;
	} else if ((insn & INSN_MASK_C_LWSP) == INSN_MATCH_C_LWSP &&
		   ((insn >> SH_RD) & 0x1f)) {
		len = 4;
		shift = 8 * (sizeof(unsigned long) - len);
	} else {
		return -EOPNOTSUPP;
	}

	/* Fault address should be aligned to length of MMIO */
	if (fault_addr & (len - 1))
		return -EIO;

    printk("emulating load: pc=0x%02lx, addr=0x%02lx, len=%d, shift=%d\n",
            guest_cpu_user_regs()->sepc, fault_addr, len, shift);

    if ( vgic->is_access(vcpu, fault_addr) )
    {
        /* PLIC/APLIC access are always on 32bit */
        ASSERT( len == 4 );

        rc = vgic->emulate_load(vcpu, fault_addr, &data32);
        if ( rc < 0 )
            return rc;

        SET_RD(insn, guest_cpu_user_regs(), ((unsigned long)data32 << shift) >> shift);
    }
    else
        panic("unable to handle guest load instruction %lx at %lx\n", insn, fault_addr);

    advance_pc(guest_cpu_user_regs(), insn_len);

    return 0;
}

static int emulate_store(struct vcpu *vcpu, unsigned long fault_addr,
                         unsigned long htinst)
{
    uint32_t data32;
    int rc;
    unsigned long insn;
    int len = 0, insn_len = 0;
    struct riscv_trap utrap = { 0 };
    struct vgic *vgic = vcpu->arch.vgic;

    if ( htinst & 0x1 )
    {
        /*
         * Bit[0] == 1 implies trapped instruction value is
         * transformed instruction or custom instruction.
         */
        insn = htinst | INSN_16BIT_MASK;
        insn_len = ( htinst & 0x2 ) ? INSN_LEN(insn) : 2;
    }
    else
    {
        /*
        * Bit[0] == 0 implies trapped instruction value is
        * zero or special value.
        */
        insn = riscv_vcpu_unpriv_read(vcpu, true, guest_cpu_user_regs()->sepc,
                                      &utrap);
        if ( utrap.scause )
        {
            /* Redirect trap if we failed to read instruction */
            utrap.sepc = guest_cpu_user_regs()->sepc;
            printk("TODO: we failed to read the trapped insns, "
                    "so redirect trap to guest\n");
            return 1;
        }
        insn_len = INSN_LEN(insn);
    }

    data32 = GET_RS2(insn, guest_cpu_user_regs());

    if ( (insn & INSN_MASK_SW) == INSN_MATCH_SW )
        len = 4;
    else if ( (insn & INSN_MASK_SB) == INSN_MATCH_SB )
        len = 1;
    #if defined(CONFIG_64BIT)
    else if ( (insn & INSN_MASK_SD) == INSN_MATCH_SD )
        len = 8;
    #endif
    else if ( (insn & INSN_MASK_SH) == INSN_MATCH_SH )
        len = 2;
    # if defined(CONFIG_64BIT)
    else if ( (insn & INSN_MASK_C_SD) == INSN_MATCH_C_SD )
        len = 8;
    else if ( (insn & INSN_MASK_C_SDSP) == INSN_MATCH_C_SDSP &&
            ((insn >> SH_RD) & 0x1f) )
        len = 8;
    # endif
    else if ( (insn & INSN_MASK_C_SW) == INSN_MATCH_C_SW )
    {
        len = 4;
        data32 = GET_RS2S(insn, guest_cpu_user_regs());
    } else if ( (insn & INSN_MASK_C_SWSP) == INSN_MATCH_C_SWSP &&
            ((insn >> SH_RD) & 0x1f) )
    {
        len = 4;
        data32 = GET_RS2C(insn, guest_cpu_user_regs());
    }
    else
        return -EOPNOTSUPP;

    /* Fault address should be aligned to length of MMIO */
    if ( fault_addr & (len - 1) )
        return -EIO;

    if ( vgic->is_access(vcpu, fault_addr) )
    {
        /* PLIC/APLIC access are always on 32bit */
        ASSERT(len == 4);
        rc = vgic->emulate_store(vcpu, fault_addr, data32);
        if ( rc < 0 )
            return rc;
    }
    else
        panic("unable to handle guest store instruction %lx at %lx\n", insn, fault_addr);

    advance_pc(guest_cpu_user_regs(), insn_len);
    return 0;
}

static void handle_guest_sbi_ecall(struct cpu_user_regs *regs)
{
    local_irq_enable();
    vsbi_handle_ecall(current, regs);
    local_irq_disable();
}

static void handle_guest_page_fault(unsigned long cause, struct cpu_user_regs *regs)
{
    unsigned long addr;

    BUG_ON(cause != CAUSE_LOAD_GUEST_PAGE_FAULT && cause != CAUSE_STORE_GUEST_PAGE_FAULT);

    addr = get_faulting_gpa();

    if ( cause == CAUSE_LOAD_GUEST_PAGE_FAULT )
    {
        if ( emulate_load(current, addr, csr_read(CSR_HTINST)) )
        {
            panic("%s: unable to handle faulted guest load @ addr 0x%02lx\n", __func__, addr);
        }
    }
    else if ( cause == CAUSE_STORE_GUEST_PAGE_FAULT )
    {
        if ( emulate_store(current, addr, csr_read(CSR_HTINST)) )
            panic("%s: unable to handle faulted guest store @ addr 0x%02lx\n", __func__, addr);
    }
}

void do_trap(struct cpu_user_regs *cpu_regs)
{
    register_t pc = cpu_regs->sepc;
    unsigned long cause = csr_read(CSR_SCAUSE);
    if ( !(cpu_regs->hstatus & HSTATUS_SPV) )
    {
        uint32_t instr = read_instr(pc);

        if ( is_valid_bugaddr(instr) )
        {
            if ( !do_bug_frame(cpu_regs, pc) )
            {
                cpu_regs->sepc += GET_INSN_LENGTH(instr);
                return;
            }
        }
    } else {
        enter_hypervisor_from_guest();
    }

    if ( cause & CAUSE_IRQ_FLAG )
    {
        /* Handle interrupt */
        unsigned long icause = cause & ~CAUSE_IRQ_FLAG;
        switch ( icause )
        {
        case IRQ_S_TIMER:
            timer_interrupt(cause, cpu_regs);
            break;
        case IRQ_S_SOFT:
            csr_clear(CSR_SIP, MIP_SSIP);
            break;
        default:
            do_unexpected_trap("Unhandled interrupt", cpu_regs);
            break;
        }
    } else {
        switch ( cause )
        {
        case CAUSE_VIRTUAL_SUPERVISOR_ECALL:
            handle_guest_sbi_ecall(cpu_regs);
            break;
        case CAUSE_LOAD_GUEST_PAGE_FAULT:
        case CAUSE_STORE_GUEST_PAGE_FAULT:
            handle_guest_page_fault(cause, cpu_regs);
            break;
        default:
            do_unexpected_trap("Unhandled exception", cpu_regs);
            break;
        }
    }

    if ( (cpu_regs->hstatus & HSTATUS_SPV) )
        leave_hypervisor_to_guest();
}

void show_registers(const struct cpu_user_regs *regs)
{
    dump_csrs(NULL); /* TODO do we need to pass a context ? */
    printk("\n");
    dump_general_regs(regs);
}

void show_execution_state(const struct cpu_user_regs *regs)
{
    show_registers(regs);
}

enum mc_disposition arch_do_multicall_call(struct mc_state *state)
{
    struct multicall_entry *multi = &state->call;

    if ( multi->op >= ARRAY_SIZE(hypercall_args))
    {
        multi->result = -ENOSYS;
        return mc_continue;
    }

    call_handlers_riscv(multi->op, multi->result, multi->args[0], multi->args[1],
                        multi->args[2], multi->args[3], multi->args[4]);

    return likely(!current->hcall_preempted) ? mc_continue : mc_preempt;
}

void arch_hypercall_tasklet_result(struct vcpu *v, long res)
{
    struct cpu_user_regs *regs = &v->arch.cpu_info->guest_cpu_user_regs;
    regs->a0 = res;
}

void vcpu_show_execution_state(struct vcpu *v)
{
    assert_failed("need to be implented");
}

