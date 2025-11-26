/* SPDX-License-Identifier: GPL-2.0-only */

#ifndef ASM__RISCV__AIA_H
#define ASM__RISCV__AIA_H

#include <xen/percpu.h>
#include <xen/spinlock.h>

struct vcpu;

bool aia_usable(void);

void aia_init(void);

unsigned int vgein_assign(struct vcpu *v);
void vgein_release(struct vcpu *v, unsigned int vgen_id);

void vcpu_aia_init(struct vcpu *v);

void hgei_interrupt(void);

bool vcpu_aia_has_interrupts(const struct vcpu *vcpu, uint64_t mask);

#endif /* ASM__RISCV__ACPI_H */
