/* SPDX-License-Identifier: GPL-2.0-only */

#ifndef ASM__RISCV__SETUP_H
#define ASM__RISCV__SETUP_H

#include <xen/types.h>

#include <public/xen.h>

struct domain;
struct dt_device_node;
struct rangeset;

extern domid_t max_init_domid;

void setup_mm(void);

void copy_from_paddr(void *dst, paddr_t paddr, unsigned long len);

void init_csr_masks(void);

/* TODO: move somewhere to common header? */
/*
 * Retrieves the interrupts configuration from a device tree node and maps
 * those interrupts to the target domain.
 *
 * Returns:
 *   < 0 error
 *   0   success
 */
int map_device_irqs_to_domain(struct domain *d, struct dt_device_node *dev,
                              bool need_mapping,
                              struct rangeset *irq_ranges);

#endif /* ASM__RISCV__SETUP_H */

/*
 * Local variables:
 * mode: C
 * c-file-style: "BSD"
 * c-basic-offset: 4
 * indent-tabs-mode: nil
 * End:
 */
