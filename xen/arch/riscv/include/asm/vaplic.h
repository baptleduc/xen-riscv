/*
 * xen/arch/riscv/vaplic.h
 *
 * Virtual RISC-V Advanced Platform-Level Interrupt Controller support
 *
 * Copyright (c) 2023 Microchip.
 *
 */

#ifndef __ASM_RISCV_VAPLIC_H__
#define __ASM_RISCV_VAPLIC_H__

#include <asm/gic.h>

#define to_vaplic(v) container_of(v, struct vaplic, base)

struct vaplic {
    unsigned int guest_file;
    struct vgic base;
};

struct vaplic* vaplic_alloc(struct vcpu *vcpu);
void vaplic_free(struct vaplic *v);

#endif