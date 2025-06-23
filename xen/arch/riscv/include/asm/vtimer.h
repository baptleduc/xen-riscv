/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * (c) 2023-2024 Vates
 */

#ifndef ASM__RISCV__VTIMER_H
#define ASM__RISCV__VTIMER_H

#include <xen/timer.h>

struct domain;
struct vcpu;
struct xen_arch_domainconfig;

struct vtimer {
    struct vcpu *v;
    struct timer timer;
};

int vcpu_vtimer_init(struct vcpu *v);
void vcpu_timer_destroy(struct vcpu *v);

int domain_vtimer_init(struct domain *d, struct xen_arch_domainconfig *config);

void vtimer_set_timer(struct vtimer *t, const uint64_t ticks);

void vtimer_save(struct vcpu *v);
void vtimer_restore(struct vcpu *v);

#endif /* ASM__RISCV__VTIMER_H */
