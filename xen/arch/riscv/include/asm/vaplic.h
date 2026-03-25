/* SPDX-License-Identifier: MIT */
/*
 * xen/arch/riscv/vaplic.c
 *
 * Virtual RISC-V Advanced Platform-Level Interrupt Controller support
 *
 * Copyright (c) Microchip.
 */

#ifndef ASM__RISCV__VAPLIC_H
#define ASM__RISCV__VAPLIC_H

#include <xen/kernel.h>
#include <xen/types.h>

#include <asm/intc.h>

struct domain;

#define to_vaplic(v) container_of(v, struct vaplic, base)

struct vaplic_regs {
    uint32_t domaincfg;
    uint32_t smsiaddrcfg;
    uint32_t smsiaddrcfgh;
};

struct vaplic {
    struct vintc base;
    struct vaplic_regs regs;
};

int domain_vaplic_init(struct domain *d);
void domain_vaplic_deinit(struct domain *d);

void vaplic_state_save(struct vcpu *v);
void vaplic_state_restore(struct vcpu *v);

void vaplic_reconfigure_target(struct vcpu *v, unsigned int guest_file_id, unsigned long old_pcpu);

#endif /* ASM__RISCV__VAPLIC_H */
