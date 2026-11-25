/* SPDX-License-Identifier: MIT */
/*
 * RISC-V IOMMU register layout and in-memory data structures, as defined by
 * the RISC-V IOMMU Architecture Specification v1.0.
 *
 * Copyright (C) 2024 Microchip
 */

#ifndef RISCV_IOMMU_PRIVATE_H
#define RISCV_IOMMU_PRIVATE_H

#include <xen/bitops.h>
#include <xen/const.h>
#include <xen/macros.h>
#include <xen/types.h>

/* Supported version: v1.0 */
#define RISCV_IOMMU_VERSION             0x10

/* Memory-mapped registers */
#define RISCV_IOMMU_REG_CAP             0x0000
#define RISCV_IOMMU_REG_FCTL            0x0008
#define RISCV_IOMMU_REG_DDTP            0x0010
#define RISCV_IOMMU_REG_CQB             0x0018
#define RISCV_IOMMU_REG_CQH             0x0020
#define RISCV_IOMMU_REG_CQT             0x0024
#define RISCV_IOMMU_REG_CQCSR           0x0048
#define RISCV_IOMMU_REG_FQCSR           0x004C
#define RISCV_IOMMU_REG_PQCSR           0x0050

/* Capabilities */
#define RISCV_IOMMU_CAP_VERSION         GENMASK_ULL(7, 0)
#define RISCV_IOMMU_CAP_SV39X4          BIT(17, ULL)
#define RISCV_IOMMU_CAP_SV48X4          BIT(18, ULL)
#define RISCV_IOMMU_CAP_SV57X4          BIT(19, ULL)
#define RISCV_IOMMU_CAP_PAS             GENMASK_ULL(37, 32)

/* Features control */
#define RISCV_IOMMU_FCTL_BE             BIT(0, U)
#define RISCV_IOMMU_FCTL_WSI            BIT(1, U)
#define RISCV_IOMMU_FCTL_GXL            BIT(2, U)

/* Device directory table pointer */
#define RISCV_IOMMU_DDTP_MODE           GENMASK_ULL(3, 0)
#define RISCV_IOMMU_DDTP_BUSY           BIT(4, ULL)

#define RISCV_IOMMU_DDTP_MODE_OFF       0
#define RISCV_IOMMU_DDTP_MODE_BARE      1
#define RISCV_IOMMU_DDTP_MODE_1LVL      2
#define RISCV_IOMMU_DDTP_MODE_2LVL      3
#define RISCV_IOMMU_DDTP_MODE_3LVL      4

/* Queue base registers (CQB/FQB/PQB) */
#define RISCV_IOMMU_QUEUE_LOG2SZ        GENMASK_ULL(4, 0)

/* Command/fault/page-request queue CSRs */
#define RISCV_IOMMU_QUEUE_EN            BIT(0, U)
#define RISCV_IOMMU_QUEUE_ACTIVE        BIT(16, U)
#define RISCV_IOMMU_QUEUE_BUSY          BIT(17, U)

/* Commands */
#define RISCV_IOMMU_CMD_OPCODE          GENMASK_ULL(6, 0)
#define RISCV_IOMMU_CMD_FUNC            GENMASK_ULL(9, 7)

#define RISCV_IOMMU_CMD_IOFENCE_OPCODE  2
#define RISCV_IOMMU_CMD_IOFENCE_FUNC_C  0
#define RISCV_IOMMU_CMD_IOFENCE_PR      BIT(12, ULL)
#define RISCV_IOMMU_CMD_IOFENCE_PW      BIT(13, ULL)

struct riscv_iommu_command {
    uint64_t dword0;
    uint64_t dword1;
};

/*
 * With PR and PW, the IOFENCE.C also completes only once the reads and writes
 * of devices that the IOMMU has already translated have been committed to the
 * global ordering point: none of them still targets memory unmapped by the
 * commands before it.
 */
static inline void riscv_iommu_cmd_iofence(struct riscv_iommu_command *cmd)
{
    cmd->dword0 = MASK_INSR(RISCV_IOMMU_CMD_IOFENCE_OPCODE,
                            RISCV_IOMMU_CMD_OPCODE) |
                  MASK_INSR(RISCV_IOMMU_CMD_IOFENCE_FUNC_C,
                            RISCV_IOMMU_CMD_FUNC) |
                  RISCV_IOMMU_CMD_IOFENCE_PR | RISCV_IOMMU_CMD_IOFENCE_PW;
    cmd->dword1 = 0;
}

struct riscv_iommu_queue {
    void *base;             /* Xen virtual address of the queue */
    unsigned int order;     /* Allocation order, in pages */
    unsigned int mask;      /* Number of entries - 1 */
    unsigned int tail;      /* Shadow of the producer index (CQ only) */
};

struct riscv_iommu_device {
    struct device *dev;
    void __iomem *regs;

    uint64_t caps;
    uint32_t fctl;

    struct riscv_iommu_queue cmdq;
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
