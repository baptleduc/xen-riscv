/* SPDX-License-Identifier: GPL-2.0-only */

#ifndef ASM__RISCV__AIA_H
#define ASM__RISCV__AIA_H

#include <xen/percpu.h>
#include <xen/spinlock.h>

struct vcpu;

struct vgein_bmp {
    unsigned long *bmp;
    spinlock_t lock;
    struct vcpu *owners[BITS_PER_LONG];
    unsigned int geilen;
};

DECLARE_PER_CPU(struct vgein_bmp, vgein_bmp);

bool aia_available(void);

int aia_init(void);

int vgein_init(unsigned int cpu);
unsigned int vgein_assign(struct vcpu *v);
void vgein_release(struct vcpu *v, unsigned int vgen_id);

void hgei_interrupt(void);

bool vcpu_aia_has_interrupts(const struct vcpu *vcpu, uint64_t mask);

#endif /* ASM__RISCV__ACPI_H */
