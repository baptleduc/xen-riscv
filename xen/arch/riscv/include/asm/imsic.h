/* SPDX-License-Identifier: MIT */

/*
 * xen/arch/riscv/imsic.h
 *
 * RISC-V Incoming MSI Controller support
 *
 * (c) 2023 Microchip Technology Inc.
 */

#ifndef ASM__RISCV__IMSIC_H
#define ASM__RISCV__IMSIC_H

#include <xen/spinlock.h>
#include <xen/stdbool.h>
#include <xen/types.h>

#define IMSIC_MMIO_PAGE_SHIFT   12
#define IMSIC_MMIO_PAGE_SZ      (1UL << IMSIC_MMIO_PAGE_SHIFT)

#define IMSIC_MIN_ID            63
#define IMSIC_MAX_ID            2048

#define IMSIC_EIDELIVERY        0x70

#define IMSIC_EITHRESHOLD       0x72

#define IMSIC_EIP0              0x80
#define IMSIC_EIPx_BITS         32

#define IMSIC_EIE0              0xC0

struct imsic_msi {
    paddr_t base_addr;
    unsigned long offset;
};

struct imsic_mmios {
    paddr_t base_addr;
    unsigned long size;
    bool harts[NR_CPUS];
};

struct imsic_config {
    /* base address */
    paddr_t base_addr;

    /* Bits representing Guest index, HART index, and Group index */
    unsigned int guest_index_bits;
    unsigned int hart_index_bits;
    unsigned int group_index_bits;
    unsigned int group_index_shift;

    /* imsic phandle */
    unsigned int phandle;

    /* number of parent irq */
    unsigned int nr_parent_irqs;

    /* number off interrupt identities */
    unsigned int nr_ids;

    /* mmios */
    unsigned int nr_mmios;
    struct imsic_mmios *mmios;

    /* MSI */
    struct imsic_msi msi[NR_CPUS];

    /* a check that IMSIC is used */
    bool is_used;

    /* lock */
    spinlock_t lock;
};

struct dt_device_node;
int imsic_init(struct dt_device_node *n);

struct imsic_config;
const struct imsic_config *imsic_get_config(void);

void imsic_irq_enable(unsigned int hwirq);
void imsic_irq_disable(unsigned int hwirq);

void imsic_ids_local_delivery(bool enable);

#endif /* ASM__RISCV__IMSIC_H */
