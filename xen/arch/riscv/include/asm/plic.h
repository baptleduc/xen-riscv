/* SPDX-License-Identifier: GPL-2.0-or-later */

/*
 * RISC-V Platform-Level Interrupt Controller support
 */

#ifndef __ASM_RISCV_PLIC_H__
#define __ASM_RISCV_PLIC_H__

#include <asm/setup.h>

/* Find the interrupt controller and set up the callback to translate
 * device tree IRQ.
 */
extern void plic_preinit(void);

static inline bool is_plic_access(unsigned long addr)
{
    return PLIC_BASE < addr && addr < PLIC_END;
}

#endif
