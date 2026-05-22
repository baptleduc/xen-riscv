/* SPDX-License-Identifier: GPL-2.0-only */

#ifndef RISCV_VPLIC_H
#define RISCV_VPLIC_H

#include <xen/kernel.h>
#include <xen/types.h>

struct domain;

int domain_vplic_init(struct domain *d);
void domain_vplic_deinit(struct domain *d);

#endif /* RISCV_VPLIC_H */
