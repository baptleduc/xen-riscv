/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Based on Linux 6.16 arch/riscv/include/asm/gpr-num.h, with the
 * register list turned into GPR_LIST() instead of being open-coded
 * with .irp, so that it can also be used outside of assembly.
 */
#ifndef RISCV_GPR_NUM_H
#define RISCV_GPR_NUM_H

/*
 * GPRs by ABI name, together with their register number (x0 .. x31).
 *
 * This is the single source of truth for the mapping; users expand it with
 * their own per-register macro @x, and @sep as the separator to put between
 * the entries. Among them, the layout of struct cpu_user_regs is checked
 * against this list at build time (see regs_gpr_ptr()), so neither list can
 * be changed without the other.
 */
#define GPR_LIST(x, sep)                                            \
    x(0,  zero) sep x(1,  ra)  sep x(2,  sp)  sep x(3,  gp)  sep    \
    x(4,  tp)   sep x(5,  t0)  sep x(6,  t1)  sep x(7,  t2)  sep    \
    x(8,  s0)   sep x(9,  s1)  sep x(10, a0)  sep x(11, a1)  sep    \
    x(12, a2)   sep x(13, a3)  sep x(14, a4)  sep x(15, a5)  sep    \
    x(16, a6)   sep x(17, a7)  sep x(18, s2)  sep x(19, s3)  sep    \
    x(20, s4)   sep x(21, s5)  sep x(22, s6)  sep x(23, s7)  sep    \
    x(24, s8)   sep x(25, s9)  sep x(26, s10) sep x(27, s11) sep    \
    x(28, t3)   sep x(29, t4)  sep x(30, t5)  sep x(31, t6)

/* Number of GPRs described by GPR_LIST(). */
#define NR_GPRS 32

#ifdef __ASSEMBLER__

/*
 * Generate the .L_gpr_num_<name> assembler symbols, used to turn a register
 * name emitted by the compiler into a register number.
 */
#define GPR_NUM_EQU(num, name)  .equ .L_gpr_num_##name, num
GPR_LIST(GPR_NUM_EQU, ;)
#undef GPR_NUM_EQU

#else /* __ASSEMBLER__ */

/* The same symbols, defined from within an asm() statement. */
#define GPR_NUM_EQU(num, name)  ".equ .L_gpr_num_" #name ", " #num
#define DEFINE_ASM_GPR_NUMS     "\n" GPR_LIST(GPR_NUM_EQU, "\n")

#endif /* __ASSEMBLER__ */

#endif /* RISCV_GPR_NUM_H */
