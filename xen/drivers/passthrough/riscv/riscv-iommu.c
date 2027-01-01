/* SPDX-License-Identifier: MIT */
/*
 * RISC-V IOMMU driver.
 *
 * Supported:
 *  - platform (device tree) masters, possibly with several device IDs;
 *  - single stage (G-stage only) translation, the G-stage page tables are
 *    shared with the P2M;
 *  - 1, 2 and 3 level device directory tables;
 *  - wired interrupts;
 *  - SiFive IOMMU-22 custom initialization and 2-cell bindings.
 *
 * Not supported (yet):
 *  - first stage translation and process directory tables;
 *  - MSI translation (MSI_FLAT/MSI_MRIF) and MSI notification;
 *  - PCIe (ATS, PRI and the page request queue);
 *  - masters protected by more than one IOMMU;
 *  - big endian accesses and hardware performance monitoring.
 *
 * Copyright (C) 2024 Microchip
 */

#include <xen/device_tree.h>
#include <xen/iommu.h>
#include <xen/iommu-fwspec.h>
#include <xen/irq.h>
#include <xen/lib.h>
#include <xen/list.h>
#include <xen/mm.h>
#include <xen/param.h>
#include <xen/sched.h>
#include <xen/sizes.h>
#include <xen/time.h>
#include <xen/vmap.h>
#include <xen/xvmalloc.h>

#include <asm/device.h>
#include <asm/io.h>
#include <asm/p2m.h>

#include "riscv-iommu.h"

#define RISCV_IOMMU_TIMEOUT     MILLISECS(1000)

#define iommu_print(lvl, iommu, fmt, ...)                               \
    printk(lvl "riscv-iommu %s: " fmt,                                  \
           dt_node_full_name(dev_to_dt((iommu)->dev)), ## __VA_ARGS__)
#define iommu_err(iommu, fmt, ...)                                      \
    iommu_print(XENLOG_ERR, iommu, fmt, ## __VA_ARGS__)
#define iommu_warn(iommu, fmt, ...)                                     \
    iommu_print(XENLOG_WARNING, iommu, fmt, ## __VA_ARGS__)
#define iommu_info(iommu, fmt, ...)                                     \
    iommu_print(XENLOG_INFO, iommu, fmt, ## __VA_ARGS__)
#define iommu_dbg(iommu, fmt, ...) do {                                 \
    if ( IS_ENABLED(CONFIG_DEBUG) )                                     \
        iommu_print(XENLOG_DEBUG, iommu, fmt, ## __VA_ARGS__);          \
} while ( false )

#define dev_print(lvl, dev, fmt, ...)                                       \
    printk(lvl "riscv-iommu: %s: " fmt, dt_node_full_name(dev_to_dt(dev)),  \
           ## __VA_ARGS__)

/* PPN[53:10] <-> physical address conversions */
#define phys_to_ppn(pa)     MASK_INSR(paddr_to_pfn(pa), GENMASK_ULL(53, 10))
#define ppn_to_phys(ppn)    pfn_to_paddr(MASK_EXTR(ppn, GENMASK_ULL(53, 10)))

/*
 * Number of device directory levels to use (1, 2 or 3). The IOMMU may
 * support fewer, in that case the deepest supported mode is used.
 */
static unsigned int __initdata ddt_levels = 3;
integer_param("riscv-iommu-ddt-levels", ddt_levels);

static DEFINE_SPINLOCK(riscv_iommu_list_lock);
static LIST_HEAD(riscv_iommu_list);

/* Per Xen domain data */
struct riscv_iommu_domain {
    spinlock_t lock;
    /* Masters assigned to the domain */
    struct list_head masters;
};

/* Per master data, kept in iommu_fwspec->iommu_priv */
struct riscv_iommu_master {
    struct device *dev;
    struct riscv_iommu_device *iommu;
    /* Domain the master is assigned to, NULL if none */
    struct domain *d;
    struct list_head list;
    /*
     * Translation options of each device ID, from the second cell of the
     * "iommus" specifiers (SiFive IOMMU-22 bindings, #iommu-cells == 2).
     */
    uint32_t opts[];
};

/* Device directory index geometry, see "Device-directory-table (DDT)" */
struct riscv_iommu_ddi {
    unsigned int shift;
    unsigned int width;
};

static const struct riscv_iommu_ddi ddi_base[] = {
    { .shift = 0,  .width = 7 },
    { .shift = 7,  .width = 9 },
    { .shift = 16, .width = 8 },
};

static const struct riscv_iommu_ddi ddi_ext[] = {
    { .shift = 0,  .width = 6 },
    { .shift = 6,  .width = 9 },
    { .shift = 15, .width = 9 },
};

static uint32_t iommu_read32(const struct riscv_iommu_device *iommu,
                             unsigned int off)
{
    return readl(iommu->regs + off);
}

static void iommu_write32(struct riscv_iommu_device *iommu,
                          unsigned int off, uint32_t val)
{
    writel(val, iommu->regs + off);
}

static uint64_t iommu_read64(const struct riscv_iommu_device *iommu,
                             unsigned int off)
{
    /* RV32 has no 8-byte accesses: it would need two 4-byte ones. */
    BUILD_BUG_ON(!IS_ENABLED(CONFIG_RISCV_64));

    return readq(iommu->regs + off);
}

static void iommu_write64(struct riscv_iommu_device *iommu,
                          unsigned int off, uint64_t val)
{
    /*
     * RV32 has no 8-byte accesses: it would need two 4-byte ones, which the
     * specification allows, the high half first as the low one holds the
     * fields starting an action (ddtp.MODE, tr_req_ctl.Go/Busy).
     */
    BUILD_BUG_ON(!IS_ENABLED(CONFIG_RISCV_64));

    writeq(val, iommu->regs + off);
}

/* Wait for the IOMMU to have processed the last write to DDTP. */
static int riscv_iommu_wait_ddtp(const struct riscv_iommu_device *iommu)
{
    s_time_t deadline = NOW() + RISCV_IOMMU_TIMEOUT;

    while ( iommu_read64(iommu, RISCV_IOMMU_REG_DDTP) & RISCV_IOMMU_DDTP_BUSY )
    {
        if ( NOW() > deadline )
        {
            iommu_err(iommu, "DDTP stays busy\n");
            return -ETIMEDOUT;
        }

        cpu_relax();
    }

    return 0;
}

/*
 * Write DDTP, which mustn't be busy (UNSPECIFIED otherwise), and wait for
 * the IOMMU to have processed it.
 */
static int riscv_iommu_write_ddtp(struct riscv_iommu_device *iommu,
                                  uint64_t ddtp)
{
    int rc = riscv_iommu_wait_ddtp(iommu);

    if ( rc )
        return rc;

    iommu_write64(iommu, RISCV_IOMMU_REG_DDTP, ddtp);

    return riscv_iommu_wait_ddtp(iommu);
}

static struct riscv_iommu_device *riscv_iommu_find(const struct device *dev)
{
    struct riscv_iommu_device *iommu, *found = NULL;

    spin_lock(&riscv_iommu_list_lock);
    list_for_each_entry ( iommu, &riscv_iommu_list, list )
    {
        if ( iommu->dev == dev )
        {
            found = iommu;
            break;
        }
    }
    spin_unlock(&riscv_iommu_list_lock);

    return found;
}

static struct riscv_iommu_master *riscv_iommu_master_get(struct device *dev)
{
    const struct iommu_fwspec *fwspec = dev_iommu_fwspec_get(dev);

    return fwspec ? fwspec->iommu_priv : NULL;
}

/*
 * Wait for the busy bit of qcsr to clear, i.e. for the IOMMU to have
 * processed the last write to qcsr, as writing qcsr while it is busy is
 * UNSPECIFIED, and return in *csr the value read from qcsr then. A busy bit
 * that never clears means a hung IOMMU: it isn't recovered.
 */
static int riscv_iommu_wait_qcsr(const struct riscv_iommu_device *iommu,
                                 unsigned int qcsr, uint32_t *csr)
{
    s_time_t deadline = NOW() + RISCV_IOMMU_TIMEOUT;

    while ( (*csr = iommu_read32(iommu, qcsr)) & RISCV_IOMMU_QUEUE_BUSY )
    {
        if ( NOW() > deadline )
            return -ETIMEDOUT;

        cpu_relax();
    }

    return 0;
}

/* Command queue */

/* Write a command to the queue once it has a free slot. */
static int riscv_iommu_cmdq_post(struct riscv_iommu_device *iommu,
                                 const struct riscv_iommu_command *cmd)
{
    struct riscv_iommu_queue *q = &iommu->cmdq;
    unsigned int next = (q->tail + 1) & q->mask;
    s_time_t deadline = NOW() + RISCV_IOMMU_TIMEOUT;

    /* The queue is full while cqh is at tail + 1. */
    while ( (iommu_read32(iommu, RISCV_IOMMU_REG_CQH) & q->mask) == next )
    {
        if ( NOW() > deadline )
            return -ETIMEDOUT;

        cpu_relax();
    }

    ((struct riscv_iommu_command *)q->base)[q->tail] = *cmd;
    q->tail = next;

    /* writel() orders the command write before the doorbell. */
    iommu_write32(iommu, RISCV_IOMMU_REG_CQT, q->tail);

    return 0;
}

/*
 * Post an IOFENCE.C and wait for it to complete, i.e. for cqh to move past
 * it: all the commands fetched before it have then completed and been
 * committed.
 */
static int riscv_iommu_cmdq_sync(struct riscv_iommu_device *iommu)
{
    const struct riscv_iommu_queue *q = &iommu->cmdq;
    struct riscv_iommu_command fence;
    s_time_t deadline;
    int rc;

    riscv_iommu_build_cmd_iofence(&fence);

    rc = riscv_iommu_cmdq_post(iommu, &fence);
    if ( rc )
        return rc;

    /* Wait for the IOFENCE.C to complete, i.e. for cqh to reach the tail. */
    deadline = NOW() + RISCV_IOMMU_TIMEOUT;
    while ( (iommu_read32(iommu, RISCV_IOMMU_REG_CQH) & q->mask) != q->tail )
    {
        if ( NOW() > deadline )
            return -ETIMEDOUT;

        cpu_relax();
    }

    return 0;
}

/*
 * Send a command and wait for it to have taken effect.
 *
 * The IOMMU fetches commands in order but may execute them out of order, so
 * cqh moving past a command doesn't mean that it has been executed: wait for
 * an IOFENCE.C posted after it. cmdq.lock is held all along, so that the
 * commands of other CPUs don't get in between.
 *
 * A command which doesn't complete within RISCV_IOMMU_TIMEOUT, e.g. on an
 * error of the queue, is only reported.
 */
static void riscv_iommu_cmd_send(struct riscv_iommu_device *iommu,
                                 const struct riscv_iommu_command *cmd)
{
    int rc;

    spin_lock(&iommu->cmdq.lock);

    rc = riscv_iommu_cmdq_post(iommu, cmd);
    if ( !rc )
        rc = riscv_iommu_cmdq_sync(iommu);

    spin_unlock(&iommu->cmdq.lock);

    if ( rc )
        iommu_err(iommu, "command %#"PRIx64" %#"PRIx64" not completed\n",
                  cmd->dword0, cmd->dword1);
}

/* Fault queue */

static const char *riscv_iommu_fault_cause(unsigned int cause)
{
    switch ( cause )
    {
    case RISCV_IOMMU_FQ_CAUSE_INST_FAULT:
        return "instruction access fault";
    case RISCV_IOMMU_FQ_CAUSE_RD_ADDR_MISALIGNED:
        return "read address misaligned";
    case RISCV_IOMMU_FQ_CAUSE_RD_FAULT:
        return "read access fault";
    case RISCV_IOMMU_FQ_CAUSE_WR_ADDR_MISALIGNED:
        return "write/AMO address misaligned";
    case RISCV_IOMMU_FQ_CAUSE_WR_FAULT:
        return "write/AMO access fault";
    case RISCV_IOMMU_FQ_CAUSE_INST_FAULT_VS:
        return "instruction guest page fault";
    case RISCV_IOMMU_FQ_CAUSE_RD_FAULT_VS:
        return "read guest page fault";
    case RISCV_IOMMU_FQ_CAUSE_WR_FAULT_VS:
        return "write/AMO guest page fault";
    case RISCV_IOMMU_FQ_CAUSE_DMA_DISABLED:
        return "all inbound transactions disallowed";
    case RISCV_IOMMU_FQ_CAUSE_DDT_LOAD_FAULT:
        return "DDT entry load access fault";
    case RISCV_IOMMU_FQ_CAUSE_DDT_INVALID:
        return "DDT entry not valid";
    case RISCV_IOMMU_FQ_CAUSE_DDT_MISCONFIGURED:
        return "DDT entry misconfigured";
    case RISCV_IOMMU_FQ_CAUSE_TTYPE_BLOCKED:
        return "transaction type disallowed";
    case RISCV_IOMMU_FQ_CAUSE_DDT_CORRUPTED:
        return "DDT data corruption";
    case RISCV_IOMMU_FQ_CAUSE_INTERNAL_DP_ERROR:
        return "internal data path error";
    case RISCV_IOMMU_FQ_CAUSE_PT_CORRUPTED:
        return "page table data corruption";
    default:
        return "unknown";
    }
}

static void riscv_iommu_fq_process(struct riscv_iommu_device *iommu)
{
    const struct riscv_iommu_queue *q = &iommu->fq;
    const struct riscv_iommu_fq_record *rec = q->base;
    unsigned int head, tail;
    uint32_t fqcsr;

    if ( riscv_iommu_wait_qcsr(iommu, RISCV_IOMMU_REG_FQCSR, &fqcsr) )
    {
        if ( printk_ratelimit() )
            iommu_err(iommu, "fqcsr stays busy\n");
    }
    else if ( fqcsr &
              (RISCV_IOMMU_QUEUE_MEM_FAULT | RISCV_IOMMU_QUEUE_OVERFLOW) )
    {
        if ( printk_ratelimit() )
            iommu_err(iommu, "fault queue:%s%s\n",
                      (fqcsr & RISCV_IOMMU_QUEUE_MEM_FAULT) ? " memory fault"
                                                            : "",
                      (fqcsr & RISCV_IOMMU_QUEUE_OVERFLOW) ? " overflow" : "");
        /* RW1C */
        iommu_write32(iommu, RISCV_IOMMU_REG_FQCSR, fqcsr);
    }

    /*
     * Ack the interrupt (fip is RW1C) once the errors, which would set it
     * again, are cleared, but before reading the records, as acking it
     * afterwards would lose the interrupt of a record written meanwhile.
     */
    iommu_write32(iommu, RISCV_IOMMU_REG_IPSR, RISCV_IOMMU_IPSR_FIP);

    head = iommu_read32(iommu, RISCV_IOMMU_REG_FQH) & q->mask;
    tail = iommu_read32(iommu, RISCV_IOMMU_REG_FQT) & q->mask;

    while ( head != tail )
    {
        uint64_t hdr = rec[head].hdr;
        unsigned int cause = MASK_EXTR(hdr, RISCV_IOMMU_FQ_HDR_CAUSE);
        unsigned int ttype = MASK_EXTR(hdr, RISCV_IOMMU_FQ_HDR_TTYPE);
        unsigned int devid = MASK_EXTR(hdr, RISCV_IOMMU_FQ_HDR_DID);

        if ( printk_ratelimit() )
            iommu_warn(iommu,
                       "fault: cause %u (%s) ttype %u devid %#x iotval %#"PRIx64" iotval2 %#"PRIx64"\n",
                       cause, riscv_iommu_fault_cause(cause), ttype, devid,
                       rec[head].iotval, rec[head].iotval2);

        head = (head + 1) & q->mask;
    }

    /* Finish reading the records before handing their slots back. */
    mb();
    iommu_write32(iommu, RISCV_IOMMU_REG_FQH, head);
}

/* Report and clear the command queue errors: recovery isn't implemented. */
static void riscv_iommu_cmdq_handle_errors(struct riscv_iommu_device *iommu)
{
    uint32_t cqcsr;

    if ( riscv_iommu_wait_qcsr(iommu, RISCV_IOMMU_REG_CQCSR, &cqcsr) )
    {
        if ( printk_ratelimit() )
            iommu_err(iommu, "cqcsr stays busy\n");
        return;
    }

    /* Writing cqcsr back clears the bits set (RW1C): resume the queue. */
    iommu_write32(iommu, RISCV_IOMMU_REG_CQCSR, cqcsr);

    /*
     * As the specification suggests, clear cip (RW1C) once the errors, which
     * would set it again, are cleared.
     */
    iommu_write32(iommu, RISCV_IOMMU_REG_IPSR, RISCV_IOMMU_IPSR_CIP);

    if ( (cqcsr & RISCV_IOMMU_CQCSR_ERRORS) && printk_ratelimit() )
        iommu_warn(iommu, "command queue error:%s%s%s\n",
                   (cqcsr & RISCV_IOMMU_QUEUE_MEM_FAULT) ? " memory fault"
                                                         : "",
                   (cqcsr & RISCV_IOMMU_CQCSR_CMD_TO) ? " timeout" : "",
                   (cqcsr & RISCV_IOMMU_CQCSR_CMD_ILL) ? " illegal command"
                                                       : "");
}

/*
 * Handle all the causes pending in ipsr, whichever interrupt signals them:
 * the tasklet doesn't run concurrently with itself, so the queues need no
 * lock. The handlers of the queues clear their pending bit.
 */
static void riscv_iommu_irq_tasklet(void *data)
{
    struct riscv_iommu_device *iommu = data;
    uint32_t ipsr = iommu_read32(iommu, RISCV_IOMMU_REG_IPSR);
    uint32_t unexpected = ipsr & (RISCV_IOMMU_IPSR_PMIP |
                                  RISCV_IOMMU_IPSR_PIP);

    if ( ipsr & RISCV_IOMMU_IPSR_CIP )
        riscv_iommu_cmdq_handle_errors(iommu);

    if ( ipsr & RISCV_IOMMU_IPSR_FIP )
        riscv_iommu_fq_process(iommu);

    if ( unexpected )
    {
        iommu_write32(iommu, RISCV_IOMMU_REG_IPSR, unexpected);
        iommu_warn(iommu, "unexpected interrupt, ipsr %#x\n", ipsr);
    }

    /*
     * A cause raised once ipsr was read keeps asserted a wire it shares with
     * a cause cleared above, and the APLIC doesn't signal the wire again
     * before it is deasserted: run again to handle it.
     */
    if ( iommu_read32(iommu, RISCV_IOMMU_REG_IPSR) &
         (RISCV_IOMMU_IPSR_CIP | RISCV_IOMMU_IPSR_FIP |
          RISCV_IOMMU_IPSR_PMIP | RISCV_IOMMU_IPSR_PIP) )
        tasklet_schedule(&iommu->tasklet);
}

static void riscv_iommu_irq_handler(int irq, void *dev_id)
{
    struct riscv_iommu_device *iommu = dev_id;

    /*
     * Leave the pending bits of ipsr, which drive the wires, to the tasklet:
     * the APLIC, in MSI delivery mode, doesn't signal a wire again before it
     * is deasserted. A device that keeps faulting thus can't raise interrupts
     * faster than the tasklet runs, which is only at a softirq point.
     */
    tasklet_schedule(&iommu->tasklet);
}

/* Device directory table */

static const struct riscv_iommu_ddi *
riscv_iommu_ddi(const struct riscv_iommu_device *iommu)
{
    return iommu->extended_dc ? ddi_ext : ddi_base;
}

static bool riscv_iommu_devid_valid(const struct riscv_iommu_device *iommu,
                                    uint32_t devid)
{
    const struct riscv_iommu_ddi *ddi = riscv_iommu_ddi(iommu);
    unsigned int l = iommu->ddt_levels;

    return devid < BIT(ddi[l].shift + ddi[l].width, ULL);
}

/*
 * Return the device context of @devid, allocating the intermediate levels
 * of the directory if @alloc is set. Must be called with ddt_lock held.
 */
static struct riscv_iommu_dc *
riscv_iommu_get_dc(struct riscv_iommu_device *iommu, uint32_t devid,
                   bool alloc)
{
    const struct riscv_iommu_ddi *ddi = riscv_iommu_ddi(iommu);
    unsigned int level = iommu->ddt_levels;
    uint64_t *table = iommu->ddt_root;
    unsigned int idx;

    ASSERT(spin_is_locked(&iommu->ddt_lock));

    if ( !riscv_iommu_devid_valid(iommu, devid) )
        return NULL;

    for ( ; level > 0; level-- )
    {
        uint64_t *ddte;

        idx = (devid >> ddi[level].shift) & (BIT(ddi[level].width, U) - 1);
        ddte = &table[idx];

        if ( !(*ddte & RISCV_IOMMU_DDTE_V) )
        {
            void *next;

            if ( !alloc )
                return NULL;

            next = alloc_xenheap_page();
            if ( !next )
                return NULL;

            clear_page(next);

            /*
             * The cleared table must be visible before the entry, which is
             * written with a single store not to be seen valid with a
             * partial PPN.
             */
            wmb();
            write_atomic(ddte, phys_to_ppn(virt_to_maddr(next)) |
                               RISCV_IOMMU_DDTE_V);

            /*
             * No invalidation is needed: the entry was invalid, so it can't
             * be cached, and the IODIR.INVAL_DDT the caller sends once the
             * DC is written makes the IOMMU observe all the stores to the
             * DDT done before, this one included.
             */
        }

        table = maddr_to_virt(ppn_to_phys(*ddte));
    }

    idx = devid & (BIT(ddi[0].width, U) - 1);

    BUILD_BUG_ON(sizeof(struct riscv_iommu_dc) != 64);

    return (struct riscv_iommu_dc *)
           ((uint8_t *)table +
            idx * (iommu->extended_dc ? sizeof(struct riscv_iommu_dc)
                                      : offsetof(struct riscv_iommu_dc,
                                                 msiptp)));
}

static void riscv_iommu_free_ddt(void *table, unsigned int level)
{
    unsigned int i;

    if ( level )
    {
        const uint64_t *ddte = table;

        /*
         * Free the next levels first. The recursion is bounded: level is at
         * most 2, the non-leaf levels of a 3-level directory, and decreases.
         */
        for ( i = 0; i < PAGE_SIZE / sizeof(*ddte); i++ )
            if ( ddte[i] & RISCV_IOMMU_DDTE_V )
                riscv_iommu_free_ddt(maddr_to_virt(ppn_to_phys(ddte[i])),
                                     level - 1);
    }

    free_xenheap_page(table);
}

static int __init riscv_iommu_enable_ddt(struct riscv_iommu_device *iommu)
{
    /* The mode of the requested number of levels. */
    unsigned int mode = RISCV_IOMMU_DDTP_MODE_1LVL + ddt_levels - 1;
    struct riscv_iommu_command cmd;
    uint64_t ddtp;

    if ( mode < RISCV_IOMMU_DDTP_MODE_1LVL ||
         mode > RISCV_IOMMU_DDTP_MODE_3LVL )
    {
        iommu_warn(iommu, "invalid riscv-iommu-ddt-levels=%u, using 3\n",
                   ddt_levels);
        mode = RISCV_IOMMU_DDTP_MODE_3LVL;
    }

    /* The extended format of the device context comes with MSI_FLAT. */
    iommu->extended_dc = !!(iommu->caps & RISCV_IOMMU_CAP_MSI_FLAT);

    iommu->ddt_root = alloc_xenheap_page();
    if ( !iommu->ddt_root )
        return -ENOMEM;

    clear_page(iommu->ddt_root);

    /*
     * The IOMMU may still cache device contexts and translations of a
     * directory set up before, e.g. by the firmware: switching it Off
     * doesn't drop them. Invalidate them all while it is still Off, so that
     * none is used once the new directory is enabled:
     * - IODIR.INVAL_DDT: the device contexts;
     * - IOTINVAL.GVMA: the G-stage translations of all the GSCIDs;
     * - IOTINVAL.VMA: the first-stage translations of the host address
     *   spaces (Bare G-stage), which is what the firmware would set up.
     */
    riscv_iommu_build_cmd_iodir_inval_ddt_all(&cmd);
    riscv_iommu_cmd_send(iommu, &cmd);
    riscv_iommu_build_cmd_iotinval_gvma_all(&cmd);
    riscv_iommu_cmd_send(iommu, &cmd);
    riscv_iommu_build_cmd_iotinval_vma_all(&cmd);
    riscv_iommu_cmd_send(iommu, &cmd);

    /*
     * DDTP.MODE is WARL: start from the requested number of levels and fall
     * back to fewer levels if the IOMMU doesn't support it.
     */
    for ( ; mode >= RISCV_IOMMU_DDTP_MODE_1LVL; mode-- )
    {
        ddtp = phys_to_ppn(virt_to_maddr(iommu->ddt_root)) |
               MASK_INSR(mode, RISCV_IOMMU_DDTP_MODE);

        if ( riscv_iommu_write_ddtp(iommu, ddtp) )
            goto fail;

        ddtp = iommu_read64(iommu, RISCV_IOMMU_REG_DDTP);
        if ( MASK_EXTR(ddtp, RISCV_IOMMU_DDTP_MODE) == mode )
            break;
    }

    if ( mode < RISCV_IOMMU_DDTP_MODE_1LVL )
    {
        iommu_err(iommu, "no supported device directory mode\n");
        goto fail;
    }

    iommu->ddt_mode = mode;
    iommu->ddt_levels = mode - RISCV_IOMMU_DDTP_MODE_1LVL;

    iommu_info(iommu, "%u-level device directory, %s device context\n",
               iommu->ddt_levels + 1,
               iommu->extended_dc ? "extended" : "base");

    return 0;

 fail:
    /* The IOMMU may walk the directory until it is off: rather leak it. */
    if ( !riscv_iommu_write_ddtp(iommu, MASK_INSR(RISCV_IOMMU_DDTP_MODE_OFF,
                                                  RISCV_IOMMU_DDTP_MODE)) )
        free_xenheap_page(iommu->ddt_root);
    iommu->ddt_root = NULL;

    return -EIO;
}

/* Queues */

/*
 * Write qcsr once the IOMMU isn't busy with a previous write, wait for it to
 * have processed this one, then check that the queue is on if enabled, off
 * otherwise.
 */
static int riscv_iommu_write_qcsr(struct riscv_iommu_device *iommu,
                                  unsigned int qcsr, uint32_t val)
{
    uint32_t csr;
    int rc;

    rc = riscv_iommu_wait_qcsr(iommu, qcsr, &csr);
    if ( rc )
        return rc;

    iommu_write32(iommu, qcsr, val);

    rc = riscv_iommu_wait_qcsr(iommu, qcsr, &csr);
    if ( rc )
        return rc;

    if ( MASK_EXTR(csr, RISCV_IOMMU_QUEUE_ACTIVE) !=
         MASK_EXTR(val, RISCV_IOMMU_QUEUE_EN) )
        return -EIO;

    return 0;
}

static void riscv_iommu_queue_disable(struct riscv_iommu_device *iommu,
                                      struct riscv_iommu_queue *q,
                                      unsigned int qb, unsigned int qcsr,
                                      const char *name)
{
    if ( !q->base )
        return;

    /* The IOMMU may access the queue until it is off: rather leak it. */
    if ( riscv_iommu_write_qcsr(iommu, qcsr, 0) )
        iommu_err(iommu, "%s queue doesn't turn off, leaking it\n", name);
    else
    {
        iommu_write64(iommu, qb, 0);
        free_xenheap_pages(q->base, q->order);
    }

    q->base = NULL;
}

/*
 * Allocate and enable a queue of 2^order pages (order being
 * CONFIG_RISCV_IOMMU_{CQ,FQ}_ORDER), of which the IOMMU may use only a part
 * if it doesn't support as many entries. qidx is the index register owned by
 * software: the tail of the command queue, the head of the fault queue.
 */
static int __init riscv_iommu_queue_enable(struct riscv_iommu_device *iommu,
                                           struct riscv_iommu_queue *q,
                                           unsigned int order,
                                           size_t entry_size,
                                           unsigned int qb, unsigned int qidx,
                                           unsigned int qcsr, const char *name)
{
    /*
     * Number of entries N of the queue, entry_size being a power of 2
     * (16 bytes for a command, 32 for a fault record):
     *   N = queue size / entry size
     *     = 2^(PAGE_SHIFT + order) / 2^log2(entry_size)
     *     = 2^(PAGE_SHIFT + order - log2(entry_size))
     * log2sz is log2(N); the LOG2SZ-1 field of the queue base register holds
     * log2(N) - 1.
     */
    unsigned int log2sz = PAGE_SHIFT + order - ilog2(entry_size);
    unsigned int max_log2sz;
    uint64_t base;

    /* LOG2SZ-1 is WARL: discover the maximum supported queue size. */
    iommu_write64(iommu, qb, RISCV_IOMMU_QUEUE_LOG2SZ);
    max_log2sz = MASK_EXTR(iommu_read64(iommu, qb),
                           RISCV_IOMMU_QUEUE_LOG2SZ) + 1;
    if ( log2sz > max_log2sz )
        log2sz = max_log2sz;

    /* The queue must be aligned to its size: xenheap allocations are. */
    q->base = alloc_xenheap_pages(order, 0);
    if ( !q->base )
        return -ENOMEM;

    memset(q->base, 0, PAGE_SIZE << order);
    q->order = order;
    q->mask = BIT(log2sz, U) - 1;
    q->tail = 0;

    /* Read back the base register to check that the IOMMU accepted it. */
    base = phys_to_ppn(virt_to_maddr(q->base)) |
           MASK_INSR(log2sz - 1, RISCV_IOMMU_QUEUE_LOG2SZ);
    iommu_write64(iommu, qb, base);
    if ( iommu_read64(iommu, qb) != base )
    {
        iommu_err(iommu, "%s queue base not accepted\n", name);
        free_xenheap_pages(q->base, order);
        q->base = NULL;
        return -ENODEV;
    }

    /* The index owned by software may have been left non-zero. */
    iommu_write32(iommu, qidx, 0);

    if ( riscv_iommu_write_qcsr(iommu, qcsr,
                                RISCV_IOMMU_QUEUE_EN | RISCV_IOMMU_QUEUE_IE) )
    {
        iommu_err(iommu, "%s queue doesn't become active\n", name);
        riscv_iommu_queue_disable(iommu, q, qb, qcsr, name);
        return -EIO;
    }

    iommu_dbg(iommu, "%s queue: %u entries\n", name, q->mask + 1);

    return 0;
}

/* Interrupts */

static int __init riscv_iommu_init_irqs(struct riscv_iommu_device *iommu)
{
    const struct dt_device_node *np = dev_to_dt(iommu->dev);
    unsigned int igs = MASK_EXTR(iommu->caps, RISCV_IOMMU_CAP_IGS);
    unsigned int nr = MIN(dt_number_of_irq(np), RISCV_IOMMU_INTR_COUNT);
    uint64_t icvec;
    unsigned int i;
    int rc;

    if ( igs != RISCV_IOMMU_CAP_IGS_WSI && igs != RISCV_IOMMU_CAP_IGS_BOTH )
    {
        iommu_err(iommu, "MSI only, which isn't supported\n");
        return -EOPNOTSUPP;
    }

    if ( !nr )
    {
        iommu_err(iommu, "no interrupts described\n");
        return -EINVAL;
    }

    for ( i = 0; i < nr; i++ )
    {
        rc = platform_get_irq(np, i);
        if ( rc < 0 )
        {
            iommu_err(iommu, "unable to get IRQ %u (%d)\n", i, rc);
            return rc;
        }

        iommu->irqs[i] = rc;
    }

    /*
     * Each interrupt cause is signalled on the wire of the vector icvec
     * assigns to it. The "interrupts" property of the device tree lists the
     * wires by vector: entry v is the interrupt controller input the wire of
     * vector v is connected to, which platform_get_irq() put in irqs[v] and
     * request_irq() below hooks. E.g. with two wires, described as
     * interrupts = <32 IRQ_TYPE_LEVEL_HIGH>, <33 IRQ_TYPE_LEVEL_HIGH>:
     *
     *   cause      icvec field   vector   "interrupts" entry   IRQ
     *   CQ (cip)   civ           0        <32 ...>             irqs[0] = 32
     *   FQ (fip)   fiv           1        <33 ...>             irqs[1] = 33
     *   PM (pmip)  pmiv          0        <32 ...>             irqs[0] = 32
     *   PQ (pip)   piv           1        <33 ...>             irqs[1] = 33
     *
     * The tasklet finds the causes in ipsr, so any mapping works as long as
     * it only uses described vectors: use N mod nr for cause N.
     */
    icvec = MASK_INSR(RISCV_IOMMU_INTR_CQ % nr,
                      RISCV_IOMMU_ICVEC_CIV) |
            MASK_INSR(RISCV_IOMMU_INTR_FQ % nr,
                      RISCV_IOMMU_ICVEC_FIV) |
            MASK_INSR(RISCV_IOMMU_INTR_PM % nr,
                      RISCV_IOMMU_ICVEC_PMIV) |
            MASK_INSR(RISCV_IOMMU_INTR_PQ % nr,
                      RISCV_IOMMU_ICVEC_PIV);
    iommu_write64(iommu, RISCV_IOMMU_REG_ICVEC, icvec);

    /* icvec is WARL: check that no cause uses an undescribed vector. */
    icvec = iommu_read64(iommu, RISCV_IOMMU_REG_ICVEC);
    if ( MASK_EXTR(icvec, RISCV_IOMMU_ICVEC_CIV) >= nr ||
         MASK_EXTR(icvec, RISCV_IOMMU_ICVEC_FIV) >= nr ||
         MASK_EXTR(icvec, RISCV_IOMMU_ICVEC_PMIV) >= nr ||
         MASK_EXTR(icvec, RISCV_IOMMU_ICVEC_PIV) >= nr )
    {
        iommu_err(iommu, "icvec %#"PRIx64" uses undescribed interrupts\n",
                  icvec);
        return -EINVAL;
    }

    /*
     * The queues aren't set up yet: drop the interrupts a previous owner may
     * have left pending. ipsr is RW1C: writing 1 to a bit clears it.
     */
    iommu_write32(iommu, RISCV_IOMMU_REG_IPSR,
                  RISCV_IOMMU_IPSR_CIP | RISCV_IOMMU_IPSR_FIP |
                  RISCV_IOMMU_IPSR_PMIP | RISCV_IOMMU_IPSR_PIP);

    softirq_tasklet_init(&iommu->tasklet, riscv_iommu_irq_tasklet, iommu);

    for ( i = 0; i < nr; i++ )
    {
        rc = request_irq(iommu->irqs[i], 0, riscv_iommu_irq_handler,
                         "riscv-iommu", iommu);
        if ( rc )
        {
            iommu_err(iommu, "unable to request IRQ %u (%d)\n",
                      iommu->irqs[i], rc);
            while ( i-- )
                release_irq(iommu->irqs[i], iommu);
            return rc;
        }
    }

    /* Set once all are requested: riscv_iommu_free_irqs() relies on it. */
    iommu->nr_wsi = nr;

    /* Switch to wired interrupts last: failing above leaves fctl.WSI clear. */
    iommu->fctl |= RISCV_IOMMU_FCTL_WSI;
    iommu_write32(iommu, RISCV_IOMMU_REG_FCTL, iommu->fctl);

    return 0;
}

static void riscv_iommu_free_irqs(struct riscv_iommu_device *iommu)
{
    unsigned int i;

    for ( i = 0; i < iommu->nr_wsi; i++ )
        release_irq(iommu->irqs[i], iommu);

    /* Once no interrupt can schedule it again. */
    tasklet_kill(&iommu->tasklet);
}

/*
 * SiFive IOMMU-22
 */

static int riscv_iommu_sifive_init(struct riscv_iommu_device *iommu)
{
    uint32_t val = iommu_read32(iommu, RISCV_IOMMU_REG_CUSTOM_VID);

    if ( val != RISCV_IOMMU_CUSTOM_VID_DEFAULT )
    {
        iommu_err(iommu, "unexpected SiFive version ID %#x\n", val);
        return -EINVAL;
    }

    iommu_write32(iommu, RISCV_IOMMU_REG_CUSTOM,
                  MASK_INSR(4, RISCV_IOMMU_CUSTOM_TIMEOUT) |
                  RISCV_IOMMU_CUSTOM_CG_DIS);

    return 0;
}

/* Device assignment */

static uint64_t riscv_iommu_gstage_cap(unsigned int hgatp_mode)
{
    switch ( hgatp_mode )
    {
    case HGATP_MODE_SV39X4: return RISCV_IOMMU_CAP_SV39X4;
    case HGATP_MODE_SV48X4: return RISCV_IOMMU_CAP_SV48X4;
    case HGATP_MODE_SV57X4: return RISCV_IOMMU_CAP_SV57X4;
    default:                return 0;
    }
}

/*
 * Invalidate the first nr_ids device contexts of master, set up for the domain
 * whose GSCID is gscid.
 */
static void riscv_iommu_clear_dcs(struct riscv_iommu_master *master,
                                  unsigned int nr_ids, unsigned int gscid)
{
    struct riscv_iommu_device *iommu = master->iommu;
    const struct iommu_fwspec *fwspec = dev_iommu_fwspec_get(master->dev);
    struct riscv_iommu_command cmd;
    unsigned int i;

    if ( !nr_ids )
        return;

    spin_lock(&iommu->ddt_lock);

    for ( i = 0; i < nr_ids; i++ )
    {
        struct riscv_iommu_dc *dc =
            riscv_iommu_get_dc(iommu, fwspec->ids[i], false);

        if ( !dc )
            continue;

        /*
         * First-stage translation isn't supported for now, so only
         * G-stage translations may be cached for the GSCID: see below.
         */
        ASSERT(!dc->fsc);

        /* Invalidate the context first, then the rest of it. */
        write_atomic(&dc->tc, 0);
        wmb();
        dc->iohgatp = 0;
        dc->ta = 0;
        dc->fsc = 0;

        riscv_iommu_build_cmd_iodir_inval_ddt(&cmd, fwspec->ids[i]);
        riscv_iommu_cmd_send(iommu, &cmd);
    }

    spin_unlock(&iommu->ddt_lock);

    /*
     * The IOTLB is tagged by GSCID, not by device ID: the specification
     * requires invalidating it once a DC using the GSCID is changed.
     * First-stage translation isn't supported for now, so IOTINVAL.GVMA
     * is enough.
     * Also, riscv_iommu_iotlb_flush() won't flush this IOMMU once it has no
     * master of the domain left.
     */
    riscv_iommu_build_cmd_iotinval_gvma(&cmd, gscid);
    riscv_iommu_cmd_send(iommu, &cmd);
}

static int riscv_iommu_attach(struct domain *d,
                              struct riscv_iommu_master *master)
{
    struct riscv_iommu_device *iommu = master->iommu;
    const struct iommu_fwspec *fwspec = dev_iommu_fwspec_get(master->dev);
    const struct p2m_domain *p2m = p2m_get_hostp2m(d);
    struct riscv_iommu_command cmd;
    uint64_t iohgatp;
    unsigned int i;
    int rc = 0;

    if ( !p2m->root )
    {
        dev_print(XENLOG_ERR, master->dev, "%pd has no P2M root yet\n", d);
        return -EINVAL;
    }

    if ( !(iommu->caps & riscv_iommu_gstage_cap(p2m->mode->mode)) )
    {
        dev_print(XENLOG_ERR, master->dev,
                  "G-stage mode %sx4 of %pd isn't supported by the IOMMU\n",
                  p2m->mode->name, d);
        return -EOPNOTSUPP;
    }

    /*
     * The GSCID tags what the IOMMU caches for the domain: it is the domain
     * ID, unique among the live domains. It is inserted apart from
     * construct_hgatp(), whose VMID field is narrower: 14 bits instead of 16.
     */
    BUILD_BUG_ON(DOMID_FIRST_RESERVED - 1U >
                 MASK_EXTR(~0ULL, RISCV_IOMMU_DC_IOHGATP_GSCID));
    iohgatp = construct_hgatp(p2m, 0) |
              MASK_INSR(d->domain_id, RISCV_IOMMU_DC_IOHGATP_GSCID);

    spin_lock(&iommu->ddt_lock);

    for ( i = 0; i < fwspec->num_ids; i++ )
    {
        uint32_t devid = fwspec->ids[i];
        struct riscv_iommu_dc *dc = riscv_iommu_get_dc(iommu, devid, true);
        uint64_t tc = RISCV_IOMMU_DC_TC_V;

        if ( !dc )
        {
            dev_print(XENLOG_ERR, master->dev,
                      "unable to get a device context for devid %#x\n", devid);
            rc = -ENOMEM;
            break;
        }

        if ( dc->tc & RISCV_IOMMU_DC_TC_V )
        {
            dev_print(XENLOG_ERR, master->dev, "devid %#x is already in use\n",
                      devid);
            rc = -EBUSY;
            break;
        }

        if ( iommu->tc_opts && (master->opts[i] & RISCV_IOMMU_OPTS_TC_DTF) )
            tc |= RISCV_IOMMU_DC_TC_DTF;

        dc->iohgatp = iohgatp;
        dc->ta = 0;         /* PSCID is unused: first stage is Bare */
        dc->fsc = 0;        /* iosatp.MODE = Bare */
        if ( iommu->extended_dc )
        {
            dc->msiptp = 0;
            dc->msi_addr_mask = 0;
            dc->msi_addr_pattern = 0;
        }

        /* The context must be complete before it is marked as valid. */
        wmb();
        write_atomic(&dc->tc, tc);

        /*
         * The DC was invalid, so it can't be cached, but the specification
         * still requires IODIR.INVAL_DDT after changing a DC: it
         * ensures that the IOMMU observes the new one from then on.
         */
        riscv_iommu_build_cmd_iodir_inval_ddt(&cmd, devid);
        riscv_iommu_cmd_send(iommu, &cmd);

        dev_print(XENLOG_INFO, master->dev, "devid %#x attached to %pd\n",
                  devid, d);
    }

    spin_unlock(&iommu->ddt_lock);

    if ( rc )
    {
        riscv_iommu_clear_dcs(master, i, d->domain_id);
        return rc;
    }

    master->d = d;

    return 0;
}

static void riscv_iommu_detach(struct riscv_iommu_master *master)
{
    riscv_iommu_clear_dcs(master, dev_iommu_fwspec_get(master->dev)->num_ids,
                          master->d->domain_id);

    master->d = NULL;
}

static int riscv_iommu_assign_device(struct domain *d, uint8_t devfn,
                                     struct device *dev, uint32_t flag)
{
    struct riscv_iommu_domain *rd = dom_iommu(d)->arch.priv;
    struct riscv_iommu_master *master = riscv_iommu_master_get(dev);
    int rc;

    if ( !master )
        return -ENODEV;

    if ( master->d )
        return -EBUSY;

    spin_lock(&rd->lock);

    rc = riscv_iommu_attach(d, master);
    if ( !rc )
    {
        struct list_head *pos = &rd->masters;
        struct riscv_iommu_master *m;

        /*
         * Keep the masters grouped by IOMMU, for riscv_iommu_iotlb_flush()
         * to flush each IOMMU only once.
         */
        list_for_each_entry ( m, &rd->masters, list )
        {
            if ( m->iommu == master->iommu )
            {
                pos = &m->list;
                break;
            }
        }

        list_add(&master->list, pos);
    }

    spin_unlock(&rd->lock);

    return rc;
}

static int riscv_iommu_reassign_device(struct domain *s, struct domain *t,
                                       uint8_t devfn, struct device *dev)
{
    struct riscv_iommu_master *master = riscv_iommu_master_get(dev);
    struct riscv_iommu_domain *rd = dom_iommu(s)->arch.priv;

    if ( !master || master->d != s )
    {
        dev_print(XENLOG_ERR, dev, "not assigned to %pd\n", s);
        return -ESRCH;
    }

    /* Don't allow remapping on other domain than hwdom */
    if ( t && !is_hardware_domain(t) )
        return -EPERM;

    if ( t == s )
        return 0;

    spin_lock(&rd->lock);
    list_del(&master->list);
    riscv_iommu_detach(master);
    spin_unlock(&rd->lock);

    return t ? riscv_iommu_assign_device(t, devfn, dev, 0) : 0;
}

static int riscv_iommu_dt_xlate(struct device *dev,
                                const struct dt_phandle_args *args)
{
    struct iommu_fwspec *fwspec = dev_iommu_fwspec_get(dev);
    struct riscv_iommu_device *iommu = riscv_iommu_find(fwspec->iommu_dev);
    uint32_t devid = args->args[0];

    if ( !iommu )
        return -ENODEV;

    if ( args->args_count != (iommu->tc_opts ? 2 : 1) )
        return -EINVAL;

    if ( !riscv_iommu_devid_valid(iommu, devid) )
    {
        dev_print(XENLOG_ERR, dev,
                  "devid %#x too large for the %u-level DDT\n",
                  devid, iommu->ddt_levels + 1);
        return -ERANGE;
    }

    return iommu_fwspec_add_ids(dev, &devid, 1);
}

static int riscv_iommu_add_device(uint8_t devfn, struct device *dev)
{
    struct iommu_fwspec *fwspec = dev_iommu_fwspec_get(dev);
    struct riscv_iommu_master *master;
    struct riscv_iommu_device *iommu;
    unsigned int i;

    if ( !fwspec )
        return -ENODEV;

    iommu = riscv_iommu_find(fwspec->iommu_dev);
    if ( !iommu )
        return -ENODEV;

    if ( dt_device_is_protected(dev_to_dt(dev)) )
    {
        dev_print(XENLOG_ERR, dev, "already added to the IOMMU\n");
        return -EEXIST;
    }

    master = xvzalloc_flex_struct(struct riscv_iommu_master, opts,
                                  iommu->tc_opts ? fwspec->num_ids : 0);
    if ( !master )
        return -ENOMEM;

    /*
     * The translation options of the 2-cell bindings have no place in the
     * fwspec: read them again from the "iommus" property. All its entries
     * refer to this IOMMU, in the order of fwspec->ids[].
     */
    for ( i = 0; iommu->tc_opts && i < fwspec->num_ids; i++ )
    {
        struct dt_phandle_args spec;

        if ( dt_parse_phandle_with_args(dev_to_dt(dev), "iommus",
                                        "#iommu-cells", i, &spec) ||
             spec.np != dev_to_dt(iommu->dev) || spec.args_count != 2 ||
             spec.args[0] != fwspec->ids[i] )
        {
            dev_print(XENLOG_ERR, dev, "unexpected \"iommus\" entry %u\n", i);
            xvfree(master);
            return -EINVAL;
        }

        master->opts[i] = spec.args[1];
    }

    master->dev = dev;
    master->iommu = iommu;
    fwspec->iommu_priv = master;

    /* Let Xen know that the master device is protected by an IOMMU. */
    dt_device_set_protected(dev_to_dt(dev), true);

    dev_print(XENLOG_INFO, dev, "added to %s with %u device ID(s)\n",
              dt_node_full_name(dev_to_dt(iommu->dev)), fwspec->num_ids);

    return 0;
}

static int riscv_iommu_domain_init(struct domain *d)
{
    struct riscv_iommu_domain *rd = xvzalloc(struct riscv_iommu_domain);

    if ( !rd )
        return -ENOMEM;

    spin_lock_init(&rd->lock);
    INIT_LIST_HEAD(&rd->masters);

    dom_iommu(d)->arch.priv = rd;

    /*
     * TODO: check that the IOMMU walks the in-memory data structures, the
     * page tables included, coherently with the harts: the RISC-V IOMMU
     * specification leaves it to the platform and has no capability bit
     * for it. Until then, assume it does.
     */
    iommu_set_feature(d, IOMMU_FEAT_COHERENT_WALK);

    return 0;
}

static void riscv_iommu_domain_teardown(struct domain *d)
{
    struct riscv_iommu_domain *rd = dom_iommu(d)->arch.priv;

    /* riscv_iommu_domain_init() failed or wasn't called. */
    if ( !rd )
        return;

    ASSERT(list_empty(&rd->masters));

    XVFREE(dom_iommu(d)->arch.priv);
}

static int __must_check riscv_iommu_iotlb_flush(struct domain *d, dfn_t dfn,
                                                unsigned long page_count,
                                                unsigned int flush_flags)
{
    struct riscv_iommu_domain *rd = dom_iommu(d)->arch.priv;
    struct riscv_iommu_master *master;
    struct riscv_iommu_device *prev = NULL;
    struct riscv_iommu_command cmd;

    /* Nothing cached for mappings which have only been added. */
    if ( !(flush_flags & IOMMU_FLUSHF_modified) )
        return 0;

    riscv_iommu_build_cmd_iotinval_gvma(&cmd, d->domain_id);

    spin_lock(&rd->lock);

    /*
     * Invalidate the whole GSCID: per-address invalidation isn't worth it
     * for the update rate of a shared P2M.
     * The masters are grouped by IOMMU (see riscv_iommu_assign_device()),
     * so each IOMMU is flushed only once.
     */
    list_for_each_entry ( master, &rd->masters, list )
    {
        if ( master->iommu == prev )
            continue;

        riscv_iommu_cmd_send(master->iommu, &cmd);
        prev = master->iommu;
    }

    spin_unlock(&rd->lock);

    return 0;
}

static int __must_check riscv_iommu_map_page(struct domain *d, dfn_t dfn,
                                             mfn_t mfn, unsigned int flags,
                                             unsigned int *flush_flags)
{
    /* The P2M is shared with the IOMMU: there is nothing to map. */
    return -EOPNOTSUPP;
}

static int __must_check riscv_iommu_unmap_page(struct domain *d, dfn_t dfn,
                                               unsigned int order,
                                               unsigned int *flush_flags)
{
    return -EOPNOTSUPP;
}

static const struct iommu_ops riscv_iommu_ops = {
    .page_sizes = PAGE_SIZE_4K,
    .init = riscv_iommu_domain_init,
    .hwdom_init = arch_iommu_hwdom_init,
    .teardown = riscv_iommu_domain_teardown,
    .iotlb_flush = riscv_iommu_iotlb_flush,
    .assign_device = riscv_iommu_assign_device,
    .reassign_device = riscv_iommu_reassign_device,
    .map_page = riscv_iommu_map_page,
    .unmap_page = riscv_iommu_unmap_page,
    .dt_xlate = riscv_iommu_dt_xlate,
    .add_device = riscv_iommu_add_device,
};

/* Probe */

static int __init riscv_iommu_init_check(struct riscv_iommu_device *iommu)
{
    unsigned int version, pas, mode;
    uint64_t ddtp;

    iommu->caps = iommu_read64(iommu, RISCV_IOMMU_REG_CAP);
    version = MASK_EXTR(iommu->caps, RISCV_IOMMU_CAP_VERSION);
    if ( version != RISCV_IOMMU_VERSION )
    {
        iommu_err(iommu, "unsupported version %#x\n", version);
        return -ENODEV;
    }

    if ( !(iommu->caps & (RISCV_IOMMU_CAP_SV39X4 | RISCV_IOMMU_CAP_SV48X4 |
                          RISCV_IOMMU_CAP_SV57X4)) )
    {
        iommu_err(iommu, "no G-stage translation support\n");
        return -ENODEV;
    }

    /* The IOMMU may have to access any RAM, not only its own data. */
    pas = MASK_EXTR(iommu->caps, RISCV_IOMMU_CAP_PAS);
    if ( pas < PADDR_BITS && pfn_to_paddr(max_page) > BIT(pas, ULL) )
    {
        iommu_err(iommu,
                  "%u-bit physical addresses don't cover the RAM (up to %#"PRIpaddr")\n",
                  pas, pfn_to_paddr(max_page) - 1);
        return -ENODEV;
    }

    ddtp = iommu_read64(iommu, RISCV_IOMMU_REG_DDTP);
    mode = MASK_EXTR(ddtp, RISCV_IOMMU_DDTP_MODE);
    if ( mode != RISCV_IOMMU_DDTP_MODE_OFF &&
         mode != RISCV_IOMMU_DDTP_MODE_BARE )
    {
        iommu_err(iommu, "left translating (ddtp %#"PRIx64"), refused\n",
                  ddtp);
        return -EBUSY;
    }

    if ( (iommu_read32(iommu, RISCV_IOMMU_REG_CQCSR) |
          iommu_read32(iommu, RISCV_IOMMU_REG_FQCSR) |
          iommu_read32(iommu, RISCV_IOMMU_REG_PQCSR)) &
         (RISCV_IOMMU_QUEUE_EN | RISCV_IOMMU_QUEUE_ACTIVE |
          RISCV_IOMMU_QUEUE_BUSY) )
    {
        iommu_err(iommu, "left with its queues enabled, refused\n");
        return -EBUSY;
    }

    iommu_info(iommu, "caps %#"PRIx64" (PAS %u bits)\n", iommu->caps, pas);

    return 0;
}

static int __init riscv_iommu_init_fctl(struct riscv_iommu_device *iommu)
{
    const uint32_t fctl_le64 = RISCV_IOMMU_FCTL_BE | RISCV_IOMMU_FCTL_GXL;

    /*
     * Changing fctl while the IOMMU isn't Off is UNSPECIFIED: turn off an
     * IOMMU left in Bare mode. riscv_iommu_init_check() has refused one left
     * translating or with its queues enabled.
     */
    if ( MASK_EXTR(iommu_read64(iommu, RISCV_IOMMU_REG_DDTP),
                   RISCV_IOMMU_DDTP_MODE) == RISCV_IOMMU_DDTP_MODE_BARE )
    {
        if ( riscv_iommu_write_ddtp(iommu, MASK_INSR(RISCV_IOMMU_DDTP_MODE_OFF,
                                                     RISCV_IOMMU_DDTP_MODE)) )
            return -EIO;
        iommu->found_bare = true;
    }

    /*
     * Xen is little endian and its guests are 64-bit: the P2M has a 64-bit
     * G-stage format (Sv39x4 and up). RV32 would need GXL set and Sv32x4.
     */
    BUILD_BUG_ON(!IS_ENABLED(CONFIG_RISCV_64));
    iommu->fctl = iommu_read32(iommu, RISCV_IOMMU_REG_FCTL);
    iommu->fctl &= ~(fctl_le64 | RISCV_IOMMU_FCTL_WSI);
    iommu_write32(iommu, RISCV_IOMMU_REG_FCTL, iommu->fctl);
    if ( iommu_read32(iommu, RISCV_IOMMU_REG_FCTL) & fctl_le64 )
    {
        iommu_err(iommu, "little endian 64-bit mode isn't supported\n");
        return -ENODEV;
    }

    return 0;
}

static void riscv_iommu_free(struct riscv_iommu_device *iommu)
{
    riscv_iommu_free_irqs(iommu);

    /* The IOMMU may walk the directory until it is off: rather leak it. */
    if ( iommu->ddt_root &&
         !riscv_iommu_write_ddtp(iommu,
                                 MASK_INSR(RISCV_IOMMU_DDTP_MODE_OFF,
                                           RISCV_IOMMU_DDTP_MODE)) )
        riscv_iommu_free_ddt(iommu->ddt_root, iommu->ddt_levels);

    riscv_iommu_queue_disable(iommu, &iommu->fq, RISCV_IOMMU_REG_FQB,
                              RISCV_IOMMU_REG_FQCSR, "fault");
    riscv_iommu_queue_disable(iommu, &iommu->cmdq, RISCV_IOMMU_REG_CQB,
                              RISCV_IOMMU_REG_CQCSR, "command");

    /*
     * On -ENODEV Xen goes on without the IOMMU: turn it back to Bare mode if
     * it was found in it, as Off would block the DMA of all the devices
     * behind it.
     */
    if ( iommu->found_bare &&
         riscv_iommu_write_ddtp(iommu, MASK_INSR(RISCV_IOMMU_DDTP_MODE_BARE,
                                                 RISCV_IOMMU_DDTP_MODE)) )
        iommu_err(iommu, "unable to restore Bare mode\n");

    if ( iommu->regs )
        iounmap(iommu->regs);

    xvfree(iommu);
}

static int __init riscv_iommu_probe(struct dt_device_node *np)
{
    struct riscv_iommu_device *iommu;
    paddr_t addr, size;
    uint32_t cells;
    int rc;

    iommu = xvzalloc(struct riscv_iommu_device);
    if ( !iommu )
        return -ENOMEM;

    iommu->dev = dt_to_dev(np);
    spin_lock_init(&iommu->cmdq.lock);
    spin_lock_init(&iommu->ddt_lock);
    INIT_LIST_HEAD(&iommu->list);

    rc = dt_device_get_paddr(np, 0, &addr, &size);
    if ( rc )
    {
        iommu_err(iommu, "invalid registers\n");
        goto fail;
    }

    if ( size < SZ_4K || !IS_ALIGNED(addr, SZ_4K) )
    {
        iommu_err(iommu, "registers not in an aligned 4KiB region\n");
        rc = -EINVAL;
        goto fail;
    }

    iommu->sifive_iommu_22 = dt_device_is_compatible(np, "sifive,iommu-22");

    /* Only the SiFive IOMMU-22 bindings have a second, options, cell. */
    if ( !dt_property_read_u32(np, "#iommu-cells", &cells) ||
         (cells != 1 && (cells != 2 || !iommu->sifive_iommu_22)) )
    {
        iommu_err(iommu, "missing or invalid #iommu-cells\n");
        rc = -EINVAL;
        goto fail;
    }
    iommu->tc_opts = cells == 2;

    iommu->regs = ioremap(addr, size);
    if ( !iommu->regs )
    {
        iommu_err(iommu, "unable to map registers\n");
        rc = -ENOMEM;
        goto fail;
    }

    rc = riscv_iommu_init_check(iommu);
    if ( rc )
        goto fail;

    rc = riscv_iommu_init_fctl(iommu);
    if ( rc )
        goto fail;

    if ( iommu->sifive_iommu_22 )
    {
        rc = riscv_iommu_sifive_init(iommu);
        if ( rc )
            goto fail;
    }

    /*
     * riscv_iommu_init_irqs() sets fctl.WSI, which mustn't be changed once
     * the queues are enabled: call it before enabling them.
     */
    rc = riscv_iommu_init_irqs(iommu);
    if ( rc )
        goto fail;

    rc = riscv_iommu_queue_enable(iommu, &iommu->cmdq,
                                  CONFIG_RISCV_IOMMU_CQ_ORDER,
                                  sizeof(struct riscv_iommu_command),
                                  RISCV_IOMMU_REG_CQB, RISCV_IOMMU_REG_CQT,
                                  RISCV_IOMMU_REG_CQCSR, "command");
    if ( rc )
        goto fail;

    /*
     * An IOFENCE.C on its own checks that the IOMMU fetches and executes
     * commands: cqon doesn't mean that it can.
     */
    rc = riscv_iommu_cmdq_sync(iommu);
    if ( rc )
    {
        iommu_err(iommu, "command queue not processed (cqcsr %#x)\n",
                  iommu_read32(iommu, RISCV_IOMMU_REG_CQCSR));
        goto fail;
    }

    rc = riscv_iommu_queue_enable(iommu, &iommu->fq,
                                  CONFIG_RISCV_IOMMU_FQ_ORDER,
                                  sizeof(struct riscv_iommu_fq_record),
                                  RISCV_IOMMU_REG_FQB, RISCV_IOMMU_REG_FQH,
                                  RISCV_IOMMU_REG_FQCSR, "fault");
    if ( rc )
        goto fail;

    /*
     * Once the DDT is enabled all the DMA of the devices behind the IOMMU
     * is blocked until they get a valid device context.
     */
    rc = riscv_iommu_enable_ddt(iommu);
    if ( rc )
        goto fail;

    spin_lock(&riscv_iommu_list_lock);
    list_add(&iommu->list, &riscv_iommu_list);
    spin_unlock(&riscv_iommu_list_lock);

    iommu_info(iommu, "initialized, %u wired interrupt(s)\n", iommu->nr_wsi);

    return 0;

 fail:
    riscv_iommu_free(iommu);
    return rc;
}

static const struct dt_device_match riscv_iommu_dt_match[] __initconst = {
    DT_MATCH_COMPATIBLE("riscv,iommu"),
    DT_MATCH_COMPATIBLE("sifive,iommu-22"),
    { /* sentinel */ },
};

static int __init riscv_iommu_dt_init(struct dt_device_node *dev,
                                      const void *data)
{
    int rc;

    /*
     * Even if the device can't be initialized, we don't want to give it
     * to a domain.
     */
    dt_device_set_used_by(dev, DOMID_XEN);

    rc = riscv_iommu_probe(dev);
    if ( rc )
        return rc;

    iommu_set_ops(&riscv_iommu_ops);

    return 0;
}

DT_DEVICE_START(riscv_iommu, "RISC-V IOMMU", DEVICE_IOMMU)
    .dt_match = riscv_iommu_dt_match,
    .init = riscv_iommu_dt_init,
DT_DEVICE_END

/*
 * Local variables:
 * mode: C
 * c-file-style: "BSD"
 * c-basic-offset: 4
 * indent-tabs-mode: nil
 * End:
 */
