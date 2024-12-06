/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * (c) 2023-2024 Vates
 */

#ifndef ASM__RISCV__VTIMER_H
#define ASM__RISCV__VTIMER_H

#include <xen/timer.h>

struct vcpu;

struct vtimer {
    struct vcpu *v;
    struct timer timer;
};

int vcpu_vtimer_init(struct vcpu *v);
void vcpu_timer_destroy(struct vcpu *v);

struct domain;
struct xen_arch_domainconfig;
int domain_vtimer_init(struct domain *d, struct xen_arch_domainconfig *config);

#endif /* ASM__RISCV__VTIMER_H */
