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
#include <xen/list.h>
#include <xen/macros.h>
#include <xen/spinlock.h>
#include <xen/tasklet.h>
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
#define RISCV_IOMMU_REG_FQB             0x0028
#define RISCV_IOMMU_REG_FQH             0x0030
#define RISCV_IOMMU_REG_FQT             0x0034
#define RISCV_IOMMU_REG_CQCSR           0x0048
#define RISCV_IOMMU_REG_FQCSR           0x004C
#define RISCV_IOMMU_REG_PQCSR           0x0050
#define RISCV_IOMMU_REG_IPSR            0x0054
#define RISCV_IOMMU_REG_ICVEC           0x02F8

/* Capabilities */
#define RISCV_IOMMU_CAP_VERSION         GENMASK_ULL(7, 0)
#define RISCV_IOMMU_CAP_SV39X4          BIT(17, ULL)
#define RISCV_IOMMU_CAP_SV48X4          BIT(18, ULL)
#define RISCV_IOMMU_CAP_SV57X4          BIT(19, ULL)
#define RISCV_IOMMU_CAP_MSI_FLAT        BIT(22, ULL)
#define RISCV_IOMMU_CAP_IGS             GENMASK_ULL(29, 28)
#define RISCV_IOMMU_CAP_PAS             GENMASK_ULL(37, 32)

/* Interrupt generation support (cap.IGS) */
#define RISCV_IOMMU_CAP_IGS_MSI         0
#define RISCV_IOMMU_CAP_IGS_WSI         1
#define RISCV_IOMMU_CAP_IGS_BOTH        2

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

/* Non-leaf device directory entry */
#define RISCV_IOMMU_DDTE_V              BIT(0, ULL)

/* Queue base registers (CQB/FQB/PQB) */
#define RISCV_IOMMU_QUEUE_LOG2SZ        GENMASK_ULL(4, 0)

/* Command/fault/page-request queue CSRs */
#define RISCV_IOMMU_QUEUE_EN            BIT(0, U)
#define RISCV_IOMMU_QUEUE_IE            BIT(1, U)
#define RISCV_IOMMU_QUEUE_MEM_FAULT     BIT(8, U)
#define RISCV_IOMMU_QUEUE_OVERFLOW      BIT(9, U)
#define RISCV_IOMMU_QUEUE_ACTIVE        BIT(16, U)
#define RISCV_IOMMU_QUEUE_BUSY          BIT(17, U)

#define RISCV_IOMMU_CQCSR_CMD_TO        BIT(9, U)
#define RISCV_IOMMU_CQCSR_CMD_ILL       BIT(10, U)
#define RISCV_IOMMU_CQCSR_ERRORS        (RISCV_IOMMU_QUEUE_MEM_FAULT | \
                                         RISCV_IOMMU_CQCSR_CMD_TO | \
                                         RISCV_IOMMU_CQCSR_CMD_ILL)

/* Interrupt pending status / cause to vector mapping */
#define RISCV_IOMMU_INTR_CQ             0
#define RISCV_IOMMU_INTR_FQ             1
#define RISCV_IOMMU_INTR_PM             2
#define RISCV_IOMMU_INTR_PQ             3
#define RISCV_IOMMU_INTR_COUNT          4U

#define RISCV_IOMMU_IPSR_CIP            BIT(RISCV_IOMMU_INTR_CQ, U)
#define RISCV_IOMMU_IPSR_FIP            BIT(RISCV_IOMMU_INTR_FQ, U)
#define RISCV_IOMMU_IPSR_PMIP           BIT(RISCV_IOMMU_INTR_PM, U)
#define RISCV_IOMMU_IPSR_PIP            BIT(RISCV_IOMMU_INTR_PQ, U)

#define RISCV_IOMMU_ICVEC_CIV           GENMASK_ULL(3, 0)
#define RISCV_IOMMU_ICVEC_FIV           GENMASK_ULL(7, 4)
#define RISCV_IOMMU_ICVEC_PMIV          GENMASK_ULL(11, 8)
#define RISCV_IOMMU_ICVEC_PIV           GENMASK_ULL(15, 12)

/* SiFive IOMMU-22 custom registers */
#define RISCV_IOMMU_REG_CUSTOM          0x000C
#define RISCV_IOMMU_CUSTOM_TIMEOUT      GENMASK(7, 0)
#define RISCV_IOMMU_CUSTOM_CG_DIS       BIT(14, U)
#define RISCV_IOMMU_REG_CUSTOM_VID      0x02B0
#define RISCV_IOMMU_CUSTOM_VID_DEFAULT  0x00000100

/* Device context: translation control */
#define RISCV_IOMMU_DC_TC_V             BIT(0, ULL)
#define RISCV_IOMMU_DC_TC_DTF           BIT(4, ULL)

/* Device context: IO hypervisor guest address translation and protection */
#define RISCV_IOMMU_DC_IOHGATP_GSCID    GENMASK_ULL(59, 44)

/* Options of the second #iommu-cells cell (SiFive IOMMU-22 bindings) */
#define RISCV_IOMMU_OPTS_TC_DTF         BIT(0, U)

/* Commands */
#define RISCV_IOMMU_CMD_OPCODE          GENMASK_ULL(6, 0)
#define RISCV_IOMMU_CMD_FUNC            GENMASK_ULL(9, 7)

#define RISCV_IOMMU_CMD_IOTINVAL_OPCODE 1
#define RISCV_IOMMU_CMD_IOTINVAL_FUNC_VMA 0
#define RISCV_IOMMU_CMD_IOTINVAL_FUNC_GVMA 1
#define RISCV_IOMMU_CMD_IOTINVAL_GV     BIT(33, ULL)
#define RISCV_IOMMU_CMD_IOTINVAL_GSCID  GENMASK_ULL(59, 44)

#define RISCV_IOMMU_CMD_IOFENCE_OPCODE  2
#define RISCV_IOMMU_CMD_IOFENCE_FUNC_C  0
#define RISCV_IOMMU_CMD_IOFENCE_PR      BIT(12, ULL)
#define RISCV_IOMMU_CMD_IOFENCE_PW      BIT(13, ULL)

#define RISCV_IOMMU_CMD_IODIR_OPCODE    3
#define RISCV_IOMMU_CMD_IODIR_FUNC_INVAL_DDT 0
#define RISCV_IOMMU_CMD_IODIR_DV        BIT(33, ULL)
#define RISCV_IOMMU_CMD_IODIR_DID       GENMASK_ULL(63, 40)

/* Fault queue record */
#define RISCV_IOMMU_FQ_HDR_CAUSE        GENMASK_ULL(11, 0)
#define RISCV_IOMMU_FQ_HDR_TTYPE        GENMASK_ULL(39, 34)
#define RISCV_IOMMU_FQ_HDR_DID          GENMASK_ULL(63, 40)

/* Fault record causes */
#define RISCV_IOMMU_FQ_CAUSE_INST_FAULT             1
#define RISCV_IOMMU_FQ_CAUSE_RD_ADDR_MISALIGNED     4
#define RISCV_IOMMU_FQ_CAUSE_RD_FAULT               5
#define RISCV_IOMMU_FQ_CAUSE_WR_ADDR_MISALIGNED     6
#define RISCV_IOMMU_FQ_CAUSE_WR_FAULT               7
#define RISCV_IOMMU_FQ_CAUSE_INST_FAULT_VS          20
#define RISCV_IOMMU_FQ_CAUSE_RD_FAULT_VS            21
#define RISCV_IOMMU_FQ_CAUSE_WR_FAULT_VS            23
#define RISCV_IOMMU_FQ_CAUSE_DMA_DISABLED           256
#define RISCV_IOMMU_FQ_CAUSE_DDT_LOAD_FAULT         257
#define RISCV_IOMMU_FQ_CAUSE_DDT_INVALID            258
#define RISCV_IOMMU_FQ_CAUSE_DDT_MISCONFIGURED      259
#define RISCV_IOMMU_FQ_CAUSE_TTYPE_BLOCKED          260
#define RISCV_IOMMU_FQ_CAUSE_DDT_CORRUPTED          268
#define RISCV_IOMMU_FQ_CAUSE_INTERNAL_DP_ERROR      272
#define RISCV_IOMMU_FQ_CAUSE_PT_CORRUPTED           274

/*
 * Device context in the extended format (64 bytes). The base format
 * (32 bytes) only has the fields up to fsc.
 */
struct riscv_iommu_dc {
    uint64_t tc;
    uint64_t iohgatp;
    uint64_t ta;
    uint64_t fsc;
    uint64_t msiptp;
    uint64_t msi_addr_mask;
    uint64_t msi_addr_pattern;
    uint64_t reserved;
};

struct riscv_iommu_command {
    uint64_t dword0;
    uint64_t dword1;
};

/*
 * Invalidate the first-stage translations cached for all the host address
 * spaces, i.e. for the device contexts with a Bare G-stage.
 */
static inline void riscv_iommu_build_cmd_iotinval_vma_all(
    struct riscv_iommu_command *cmd)
{
    cmd->dword0 = MASK_INSR(RISCV_IOMMU_CMD_IOTINVAL_OPCODE,
                            RISCV_IOMMU_CMD_OPCODE) |
                  MASK_INSR(RISCV_IOMMU_CMD_IOTINVAL_FUNC_VMA,
                            RISCV_IOMMU_CMD_FUNC);
    cmd->dword1 = 0;
}

/* Invalidate the G-stage translations cached for all the GSCIDs. */
static inline void riscv_iommu_build_cmd_iotinval_gvma_all(
    struct riscv_iommu_command *cmd)
{
    cmd->dword0 = MASK_INSR(RISCV_IOMMU_CMD_IOTINVAL_OPCODE,
                            RISCV_IOMMU_CMD_OPCODE) |
                  MASK_INSR(RISCV_IOMMU_CMD_IOTINVAL_FUNC_GVMA,
                            RISCV_IOMMU_CMD_FUNC);
    cmd->dword1 = 0;
}

/* Invalidate the G-stage translations cached for gscid. */
static inline void riscv_iommu_build_cmd_iotinval_gvma(
    struct riscv_iommu_command *cmd, unsigned int gscid)
{
    cmd->dword0 = MASK_INSR(RISCV_IOMMU_CMD_IOTINVAL_OPCODE,
                            RISCV_IOMMU_CMD_OPCODE) |
                  MASK_INSR(RISCV_IOMMU_CMD_IOTINVAL_FUNC_GVMA,
                            RISCV_IOMMU_CMD_FUNC) |
                  RISCV_IOMMU_CMD_IOTINVAL_GV |
                  MASK_INSR(gscid, RISCV_IOMMU_CMD_IOTINVAL_GSCID);
    cmd->dword1 = 0;
}

/*
 * With PR and PW, the IOFENCE.C also completes only once the reads and writes
 * of devices that the IOMMU has already translated have been committed to the
 * global ordering point: none of them still targets memory unmapped by the
 * commands before it.
 */
static inline void riscv_iommu_build_cmd_iofence(
    struct riscv_iommu_command *cmd)
{
    cmd->dword0 = MASK_INSR(RISCV_IOMMU_CMD_IOFENCE_OPCODE,
                            RISCV_IOMMU_CMD_OPCODE) |
                  MASK_INSR(RISCV_IOMMU_CMD_IOFENCE_FUNC_C,
                            RISCV_IOMMU_CMD_FUNC) |
                  RISCV_IOMMU_CMD_IOFENCE_PR | RISCV_IOMMU_CMD_IOFENCE_PW;
    cmd->dword1 = 0;
}

/* Invalidate the device context cached for devid. */
static inline void riscv_iommu_build_cmd_iodir_inval_ddt(
    struct riscv_iommu_command *cmd, uint32_t devid)
{
    cmd->dword0 = MASK_INSR(RISCV_IOMMU_CMD_IODIR_OPCODE,
                            RISCV_IOMMU_CMD_OPCODE) |
                  MASK_INSR(RISCV_IOMMU_CMD_IODIR_FUNC_INVAL_DDT,
                            RISCV_IOMMU_CMD_FUNC) |
                  RISCV_IOMMU_CMD_IODIR_DV |
                  MASK_INSR(devid, RISCV_IOMMU_CMD_IODIR_DID);
    cmd->dword1 = 0;
}

/* Invalidate the device contexts cached for all the device IDs. */
static inline void riscv_iommu_build_cmd_iodir_inval_ddt_all(
    struct riscv_iommu_command *cmd)
{
    cmd->dword0 = MASK_INSR(RISCV_IOMMU_CMD_IODIR_OPCODE,
                            RISCV_IOMMU_CMD_OPCODE) |
                  MASK_INSR(RISCV_IOMMU_CMD_IODIR_FUNC_INVAL_DDT,
                            RISCV_IOMMU_CMD_FUNC);
    cmd->dword1 = 0;
}

struct riscv_iommu_fq_record {
    uint64_t hdr;
    uint64_t reserved;
    uint64_t iotval;
    uint64_t iotval2;
};

struct riscv_iommu_queue {
    void *base;             /* Xen virtual address of the queue */
    unsigned int order;     /* Allocation order, in pages */
    unsigned int mask;      /* Number of entries - 1 */
    unsigned int tail;      /* Shadow of the producer index (CQ only) */
    spinlock_t lock;        /* Serializes the senders (CQ only) */
};

struct riscv_iommu_device {
    struct device *dev;
    void __iomem *regs;
    struct list_head list;

    uint64_t caps;
    uint32_t fctl;

    /* Found in Bare mode, restored by riscv_iommu_free() */
    bool found_bare;

    /* SiFive IOMMU-22 with its custom registers and 2-cell bindings */
    bool sifive_iommu_22;

    /* #iommu-cells == 2: the second cell holds translation options */
    bool tc_opts;

    /*
     * Wired interrupts: irqs[v] is the v-th interrupt of the device tree,
     * which signals the causes mapped to vector v by the icvec register.
     */
    unsigned int nr_wsi;        /* Number of wired interrupts requested */
    unsigned int irqs[RISCV_IOMMU_INTR_COUNT];
    struct tasklet tasklet;     /* Handles what they signal */

    struct riscv_iommu_queue cmdq;
    struct riscv_iommu_queue fq;

    /* Device directory table */
    unsigned int ddt_mode;
    unsigned int ddt_levels;    /* Number of non-leaf levels */
    bool extended_dc;           /* 64-byte device contexts */
    void *ddt_root;
    spinlock_t ddt_lock;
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
