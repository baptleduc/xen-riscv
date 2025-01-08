/* SPDX-License-Identifier: GPL-2.0-only */

#ifndef ASM__RISCV__SETUP_H
#define ASM__RISCV__SETUP_H

#include <xen/types.h>

#include <public/xen.h>

extern domid_t max_init_domid;

void setup_mm(void);

void copy_from_paddr(void *dst, paddr_t paddr, unsigned long len);

struct domain;
struct dt_device_node;
struct rangeset;

/* TODO: move somewhere to common header? */
int map_device_irqs_to_domain(struct domain *d, struct dt_device_node *dev,
                              bool need_mapping, struct rangeset *irq_ranges);

/* TODO: move somewhere to common header? */
void fw_unreserved_regions(paddr_t s, paddr_t e,
                           void (*cb)(paddr_t ps, paddr_t pe),
                           unsigned int first);

#endif /* ASM__RISCV__SETUP_H */

/*
 * Local variables:
 * mode: C
 * c-file-style: "BSD"
 * c-basic-offset: 4
 * indent-tabs-mode: nil
 * End:
 */
