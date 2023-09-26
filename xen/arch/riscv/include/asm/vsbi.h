/*
 * xen/arch/riscv/insclude/asm/vsbi.h
 *
 *  Handle sbi calls from guest
 *
 * Copyright (c) 2023 Microchip.
 *
 */

#ifndef __ASM_RISCV_VSBI_H__
#define __ASM_RISCV_VSBI_H__

#include <xen/sched.h>
#include <asm/processor.h>

void vsbi_handle_ecall(struct vcpu *vcpu, struct cpu_user_regs *regs);

#endif