/* SPDX-License-Identifier: MIT */
/*
 * xen/arch/riscv/vaplic.c
 *
 * Virtual RISC-V Advanced Platform-Level Interrupt Controller support
 *
 * Copyright (c) 2024 Microchip.
 *
 */

#ifndef __ASM_RISCV_VAPLIC_H
#define __ASM_RISCV_VAPLIC_H

#include <xen/types.h>

#include <asm/intc.h>

#define to_vaplic(v) container_of(v, struct vaplic, base)

struct vaplic {
    struct vintc base;
};

struct vaplic* vaplic_alloc(struct vcpu *vcpu);
void vaplic_free(struct vaplic *v);

#endif /* __ASM_RISCV_VAPLIC_H */
