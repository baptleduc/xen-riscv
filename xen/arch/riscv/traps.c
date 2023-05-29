/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Copyright (C) 2023 Vates
 *
 * RISC-V Trap handlers
 */

#include <xen/bug.h>
#include <xen/errno.h>
#include <xen/lib.h>

#include <asm/csr.h>
#include <asm/early_printk.h>
#include <asm/processor.h>
#include <asm/traps.h>

/*
 * Initialize the trap handling.
 *
 * The function is called after MMU is enabled.
 */
void trap_init(void)
{
    unsigned long addr = (unsigned long)&handle_trap;

    csr_write(CSR_STVEC, addr);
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

    if ( cause < ARRAY_SIZE(trap_causes) && trap_causes[cause] )
        return trap_causes[cause];
    return "UNKNOWN";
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

static void do_unexpected_trap(const struct cpu_user_regs *regs)
{
    unsigned long cause = csr_read(CSR_SCAUSE);

    printk("Unhandled exception: %s\n", decode_cause(cause));

    die();
}

void show_execution_state(const struct cpu_user_regs *regs)
{
    printk("implement show_execution_state(regs)\n");
}

/*
 * TODO: generic do_bug_frame() should be used instead of current
 * implementation panic(), printk() and find_text_region()
 * (virtual memory?) will be ready/merged
 */
int do_bug_frame(const struct cpu_user_regs *regs, vaddr_t pc)
{
    const struct bug_frame *start, *end;
    const struct bug_frame *bug = NULL;
    unsigned int id;
    const char *filename, *predicate;
    int lineno;

    static const struct bug_frame * const bug_frames[] = {
        &__start_bug_frames[0],
        &__stop_bug_frames_0[0],
        &__stop_bug_frames_1[0],
        &__stop_bug_frames_2[0],
        &__stop_bug_frames_3[0],
    };

    for ( id = 0; id < BUGFRAME_NR; id++ )
    {
        start = bug_frames[id];
        end   = bug_frames[id + 1];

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

static bool is_valid_bug_insn(uint32_t insn)
{
    return insn == BUG_INSN_32 ||
           (insn & COMPRESSED_INSN_MASK) == BUG_INSN_16;
}

/* There are no guests for now so  the func has to return alwasys false */
static inline bool guest_mode(void)
{
    return false;
}

/* Should be used only on Xen code */
static uint32_t read_instr(unsigned long pc)
{
    uint16_t instr16 = *(uint16_t *)pc;

    if ( guest_mode() )
    {
        printk("%s should be called only on Xen code\n", __func__);
        die();
    }

    if ( GET_INSN_LENGTH(instr16) == 2 )
        return instr16;
    else
        return *(uint32_t *)pc;
}

void do_trap(struct cpu_user_regs *cpu_regs)
{
    register_t pc = cpu_regs->sepc;
    uint32_t instr = read_instr(pc);

    if ( is_valid_bug_insn(instr) )
    {
        if ( !do_bug_frame(cpu_regs, pc) )
        {
            cpu_regs->sepc += GET_INSN_LENGTH(instr);
            return;
        }
    }

    do_unexpected_trap(cpu_regs);
}
