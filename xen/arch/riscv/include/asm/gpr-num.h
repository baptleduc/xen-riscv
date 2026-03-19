/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef RISCV_GPR_NUM_H
#define RISCV_GPR_NUM_H

/*
 * GPRs by ABI name, together with their register number (x0 .. x31).
 *
 * This is the single source of truth for the mapping: it generates the
 * .L_gpr_num_<name> assembler symbols used to turn a register name emitted
 * by the compiler into a register number, and struct cpu_user_regs is
 * checked against it at build time (see regs_get_gpr()). Neither list can
 * therefore be changed without the other.
 */
#define GPR_LIST(x)                                 \
    x(0,  zero) x(1,  ra)  x(2,  sp)  x(3,  gp)     \
    x(4,  tp)   x(5,  t0)  x(6,  t1)  x(7,  t2)     \
    x(8,  s0)   x(9,  s1)  x(10, a0)  x(11, a1)     \
    x(12, a2)   x(13, a3)  x(14, a4)  x(15, a5)     \
    x(16, a6)   x(17, a7)  x(18, s2)  x(19, s3)     \
    x(20, s4)   x(21, s5)  x(22, s6)  x(23, s7)     \
    x(24, s8)   x(25, s9)  x(26, s10) x(27, s11)    \
    x(28, t3)   x(29, t4)  x(30, t5)  x(31, t6)

#ifdef __ASSEMBLER__

#define GPR_NUM_EQU(num, name)  .equ .L_gpr_num_##name, num;
GPR_LIST(GPR_NUM_EQU)
#undef GPR_NUM_EQU

#else /* __ASSEMBLER__ */

#define GPR_NUM_EQU(num, name)  ".equ .L_gpr_num_" #name ", " #num "\n"
#define DEFINE_ASM_GPR_NUMS     GPR_LIST(GPR_NUM_EQU)

#endif /* __ASSEMBLER__ */

#endif /* RISCV_GPR_NUM_H */
