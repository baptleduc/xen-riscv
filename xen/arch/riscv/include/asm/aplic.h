/* SPDX-License-Identifier: MIT */

/*
 * xen/arch/riscv/aplic.h
 *
 * RISC-V Advanced Platform-Level Interrupt Controller support
 *
 * Copyright (c) 2023 Microchip.
 */

#ifndef ASM__RISCV__APLIC_H
#define ASM__RISCV__APLIC_H

#include <xen/types.h>

#include <asm/imsic.h>

#define APLIC_DOMAINCFG_IE      BIT(8, UL)
#define APLIC_DOMAINCFG_DM      BIT(2, UL)

#define APLIC_SOURCECFG_SM_INACTIVE     0x0
#define APLIC_SOURCECFG_SM_DETACH       0x1
#define APLIC_SOURCECFG_SM_EDGE_RISE    0x4
#define APLIC_SOURCECFG_SM_EDGE_FALL    0x5
#define APLIC_SOURCECFG_SM_LEVEL_HIGH   0x6
#define APLIC_SOURCECFG_SM_LEVEL_LOW    0x7

#define APLIC_TARGET_HART_IDX_SHIFT 18

struct aplic_regs {
    uint32_t domaincfg;
    uint32_t sourcecfg[1023];
    uint8_t _reserved1[0xBC0];

    uint32_t mmsiaddrcfg;
    uint32_t mmsiaddrcfgh;
    uint32_t smsiaddrcfg;
    uint32_t smsiaddrcfgh;
    uint8_t _reserved2[0x30];

    uint32_t setip[32];
    uint8_t _reserved3[92];

    uint32_t setipnum;
    uint8_t _reserved4[0x20];

    uint32_t in_clrip[32];
    uint8_t _reserved5[92];

    uint32_t clripnum;
    uint8_t _reserved6[32];

    uint32_t setie[32];
    uint8_t _reserved7[92];

    uint32_t setienum;
    uint8_t _reserved8[32];

    uint32_t clrie[32];
    uint8_t _reserved9[92];

    uint32_t clrienum;
    uint8_t _reserved10[32];

    uint32_t setipnum_le;
    uint32_t setipnum_be;
    uint8_t _reserved11[4088];

    uint32_t genmsi;
    uint32_t target[1023];
};

struct aplic_priv {
    /* base physical address and size */
    paddr_t paddr_start;
    paddr_t paddr_end;
    size_t  size;

    /* registers */
    volatile struct aplic_regs *regs;

    /* lock */
    spinlock_t lock;

    /* imsic configuration */
    const struct imsic_config *imsic_cfg;
};

#endif /* ASM__RISCV__APLIC_H */
