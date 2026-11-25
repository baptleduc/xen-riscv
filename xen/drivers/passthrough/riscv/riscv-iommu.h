/* SPDX-License-Identifier: MIT */
/*
 * RISC-V IOMMU register layout, as defined by the RISC-V IOMMU Architecture
 * Specification v1.0.
 *
 * Copyright (C) 2024 Microchip
 */

#ifndef RISCV_IOMMU_PRIVATE_H
#define RISCV_IOMMU_PRIVATE_H

#include <xen/bitops.h>
#include <xen/const.h>
#include <xen/types.h>

/* Supported version: v1.0 */
#define RISCV_IOMMU_VERSION             0x10

/* Memory-mapped registers */
#define RISCV_IOMMU_REG_CAP             0x0000
#define RISCV_IOMMU_REG_DDTP            0x0010
#define RISCV_IOMMU_REG_CQCSR           0x0048
#define RISCV_IOMMU_REG_FQCSR           0x004C
#define RISCV_IOMMU_REG_PQCSR           0x0050

/* Capabilities */
#define RISCV_IOMMU_CAP_VERSION         GENMASK_ULL(7, 0)
#define RISCV_IOMMU_CAP_SV39X4          BIT(17, ULL)
#define RISCV_IOMMU_CAP_SV48X4          BIT(18, ULL)
#define RISCV_IOMMU_CAP_SV57X4          BIT(19, ULL)
#define RISCV_IOMMU_CAP_PAS             GENMASK_ULL(37, 32)

/* Device directory table pointer */
#define RISCV_IOMMU_DDTP_MODE           GENMASK_ULL(3, 0)

#define RISCV_IOMMU_DDTP_MODE_OFF       0
#define RISCV_IOMMU_DDTP_MODE_BARE      1

/* Command/fault/page-request queue CSRs */
#define RISCV_IOMMU_QUEUE_EN            BIT(0, U)
#define RISCV_IOMMU_QUEUE_ACTIVE        BIT(16, U)
#define RISCV_IOMMU_QUEUE_BUSY          BIT(17, U)

struct riscv_iommu_device {
    struct device *dev;
    void __iomem *regs;

    uint64_t caps;
};

#endif /* RISCV_IOMMU_PRIVATE_H */

/*
 * Local variables:
 * mode: C
 * c-file-style: "BSD"
 * c-basic-offset: 4
 * indent-tabs-mode: nil
 * End:
 */
