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
void vgein_release(struct vcpu *v, unsigned int vgen_id, unsigned long cpu);

void hgei_interrupt(void);

bool vcpu_aia_has_interrupts(const struct vcpu *vcpu, uint64_t mask);

#ifdef CONFIG_RISCV_32
void vcpu_aia_flush_interrupts(struct vcpu *vcpu);
void vcpu_aia_sync_interrupts(struct vcpu *vcpu);
#else
static inline void vcpu_aia_flush_interrupts(struct vcpu *vcpu)
{
    /* Nothing to do as hviph is used only for RV32. */
}

static inline void vcpu_aia_sync_interrupts(struct vcpu *vcpu)
{
    /* Nothing to do as vsieh is used only for RV32. */
}
#endif

void vcpu_aia_update_hvip(const struct vcpu *v);

#endif /* ASM__RISCV__ACPI_H */
