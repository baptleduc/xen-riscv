/*
 * xen/arch/riscv/imsic.h
 *
 * RISC-V Incoming MSI Controller support
 *
 * (c) 2023 Microchip Technology Inc.
 *
 */

#ifndef __ASM_RISCV_IMSIC_H__
#define __ASM_RISCV_IMSIC_H__

#include <asm/types.h>
#include <asm/device.h>

#define IMSIC_MMIO_PAGE_SHIFT	12
#define IMSIC_MMIO_PAGE_SZ		(1UL << IMSIC_MMIO_PAGE_SHIFT)
#define IMSIC_MMIO_PAGE_LE		0x00
#define IMSIC_MMIO_PAGE_BE		0x04

#define IMSIC_MIN_ID			63
#define IMSIC_MAX_ID			2048

#define IMSIC_EIDELIVERY		0x70

#define IMSIC_EITHRESHOLD		0x72

#define IMSIC_EIP0				0x80
#define IMSIC_EIP63				0xbf
#define IMSIC_EIPx_BITS			32

#define IMSIC_EIE0				0xc0
#define IMSIC_EIE63				0xff
#define IMSIC_EIEx_BITS			32

#define IMSIC_FIRST				IMSIC_EIDELIVERY
#define IMSIC_LAST				IMSIC_EIE63

#define IMSIC_MMIO_SETIPNUM_LE	0x00
#define IMSIC_MMIO_SETIPNUM_BE	0x04

#define LOG_1(n) (((n) >= 2) ? 1 : 0)
#define LOG_2(n) (((n) >= 1<<2) ? (2 + LOG_1((n)>>2)) : LOG_1(n))

#define IMSIC_GEILEN	7 /* TODO: use config file => CONFIG_IMSIC_GEILEN */
#define IMSIC_D			(LOG_2(IMSIC_GEILEN + 1) + IMSIC_MMIO_PAGE_SHIFT)

struct imsic_config {
	/* Bits representing Guest index, HART index, and Group index */
	uint32_t guest_index_bits;
	uint32_t hart_index_bits;
	uint32_t group_index_bits;
	uint32_t group_index_shift;

	/* imsic base physical address */
	paddr_t paddr_start;
	paddr_t paddr_end;

	/* imsic base virtual address */
	vaddr_t vaddr_start;
	vaddr_t vaddr_end;

	/* imsic size */
	uint64_t size;

	/* imsic phandle */
	int32_t phandle;

	/* number of parent irq */
	uint32_t nr_parent_irqs;

	/* number off interrupt identities */
	uint32_t nr_ids;
};

int __init imsic_init(struct dt_device_node *node);
int imsic_register_domain(const struct domain *d);
int imsic_unregister_domain(const struct domain *d);
int imsic_make_dt_node(struct domain *d, void *fdt, const struct dt_device_node *node);
int imsic_get_guest_interrupt_file(const struct domain *d);

const struct imsic_config *imsic_get_config(void);

#endif