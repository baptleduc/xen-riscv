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

struct imsic_global_config {
	/*
	 * MSI Target Address Scheme
	 *
	 * XLEN-1                                                12     0
	 * |                                                     |     |
	 * -------------------------------------------------------------
	 * |xxxxxx|Group Index|xxxxxxxxxxx|HART Index|Guest Index|  0  |
	 * -------------------------------------------------------------
	 */

	/* Bits representing Guest index, HART index, and Group index */
	uint32_t guest_index_bits;
	uint32_t hart_index_bits;
	uint32_t group_index_bits;
	uint32_t group_index_shift;

	/* Global base address matching all target MSI addresses */
	paddr_t base_addr;

	/* number off guest interrupt files */
	uint32_t nr_guest_ids;

	/* Number of interrupt identities */
	uint32_t nr_ids;
};

struct imsic_local_config {
	paddr_t msi_pa;
	void *msi_va;
};

void __init imsic_init(void);
int imsic_parse_node(struct dt_device_node *node);
const struct imsic_global_config *imsic_get_global_config(void);
const struct imsic_local_config *imsic_get_local_config(unsigned int cpu);

unsigned int imsic_guest_file_alloc(domid_t domain_id);
void imsic_guest_file_free(unsigned int guest_file);

#endif