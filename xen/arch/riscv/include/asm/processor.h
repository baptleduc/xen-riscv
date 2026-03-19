/* SPDX-License-Identifier: MIT */
/******************************************************************************
 *
 * Copyright 2019 (C) Alistair Francis <alistair.francis@wdc.com>
 * Copyright 2021 (C) Bobby Eshleman <bobby.eshleman@gmail.com>
 * Copyright 2023 (C) Vates
 *
 */

#ifndef ASM__RISCV__PROCESSOR_H
#define ASM__RISCV__PROCESSOR_H

#ifndef __ASSEMBLER__

/*
 * On stack VCPU state.
 *
 * x0..x31 must remain at the start of this structure, in architectural
 * register-number order: code which resolves a register number to its saved
 * value indexes this structure directly (instruction emulation via
 * REG_PTR() from asm/riscv_encoding.h, exception table fixups via
 * regs_get_gpr()). ->zero therefore has to stay at offset 0 and must always
 * read as 0, since it supplies the value of x0 when x0 is used as a source
 * operand. The layout is checked against GPR_LIST() at build time; see
 * regs_get_gpr() in extable.c. Do not reorder these fields or insert
 * anything between them.
 */
struct cpu_user_regs
{
    unsigned long zero;
    unsigned long ra;
    unsigned long sp;
    unsigned long gp;
    unsigned long tp;
    unsigned long t0;
    unsigned long t1;
    unsigned long t2;
    unsigned long s0;
    unsigned long s1;
    unsigned long a0;
    unsigned long a1;
    unsigned long a2;
    unsigned long a3;
    unsigned long a4;
    unsigned long a5;
    unsigned long a6;
    unsigned long a7;
    unsigned long s2;
    unsigned long s3;
    unsigned long s4;
    unsigned long s5;
    unsigned long s6;
    unsigned long s7;
    unsigned long s8;
    unsigned long s9;
    unsigned long s10;
    unsigned long s11;
    unsigned long t3;
    unsigned long t4;
    unsigned long t5;
    unsigned long t6;
    unsigned long sepc;
    unsigned long sstatus;
    unsigned long hstatus;
};

/* TODO: need to implement */
#define cpu_to_core(cpu)   0
#define cpu_to_socket(cpu) 0

static inline void cpu_relax(void)
{
#ifdef __riscv_zihintpause
    /* Reduce instruction retirement. */
    __asm__ __volatile__ ( "pause" );
#else
    /* Encoding of the pause instruction */
    __asm__ __volatile__ ( ".insn r MISC_MEM, 0, 0, x0, x0, x16" );
#endif

    barrier();
}

static inline void wfi(void)
{
    __asm__ __volatile__ ("wfi");
}

/*
 * panic() isn't available at the moment so an infinite loop will be
 * used temporarily.
 * TODO: change it to panic()
 */
static inline void die(void)
{
    for ( ;; )
        wfi();
}

static inline void sfence_vma(void)
{
    asm volatile ( "sfence.vma" ::: "memory" );
}

#define dump_execution_state() run_in_exception_handler(show_execution_state)

#endif /* __ASSEMBLER__ */

#endif /* ASM__RISCV__PROCESSOR_H */

/*
 * Local variables:
 * mode: C
 * c-file-style: "BSD"
 * c-basic-offset: 4
 * indent-tabs-mode: nil
 * End:
 */
