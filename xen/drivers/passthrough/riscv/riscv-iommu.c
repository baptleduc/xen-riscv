/* SPDX-License-Identifier: MIT */
/*
 * RISC-V IOMMU driver.
 *
 * Copyright (C) 2024 Microchip
 */

#include <xen/device_tree.h>
#include <xen/iommu.h>
#include <xen/lib.h>
#include <xen/mm.h>
#include <xen/sched.h>
#include <xen/time.h>
#include <xen/vmap.h>
#include <xen/xmalloc.h>

#include <asm/device.h>
#include <asm/io.h>

#include "riscv-iommu.h"

#define RISCV_IOMMU_TIMEOUT     MILLISECS(1000)

#define iommu_print(lvl, iommu, fmt, ...)                               \
    printk(lvl "riscv-iommu %s: " fmt,                                  \
           dt_node_full_name(dev_to_dt((iommu)->dev)), ## __VA_ARGS__)
#define iommu_err(iommu, fmt, ...)                                      \
    iommu_print(XENLOG_ERR, iommu, fmt, ## __VA_ARGS__)
#define iommu_info(iommu, fmt, ...)                                     \
    iommu_print(XENLOG_INFO, iommu, fmt, ## __VA_ARGS__)
#ifdef CONFIG_DEBUG
#define iommu_dbg(iommu, fmt, ...)                                      \
    iommu_print(XENLOG_INFO, iommu, fmt, ## __VA_ARGS__)
#else
#define iommu_dbg(iommu, fmt, ...)  ((void)(iommu))
#endif

/* Physical address to PPN[53:10] conversion */
#define phys_to_ppn(pa)     MASK_INSR(paddr_to_pfn(pa), GENMASK_ULL(53, 10))

static uint32_t iommu_read32(const struct riscv_iommu_device *iommu,
                             unsigned int off)
{
    return readl(iommu->regs + off);
}

static void iommu_write32(const struct riscv_iommu_device *iommu,
                          unsigned int off, uint32_t val)
{
    writel(val, iommu->regs + off);
}

static uint64_t iommu_read64(const struct riscv_iommu_device *iommu,
                             unsigned int off)
{
    /* RV32 would need two 4-byte reads, see iommu_write64(). */
    BUILD_BUG_ON(!IS_ENABLED(CONFIG_RISCV_64));

    return readq(iommu->regs + off);
}

static void iommu_write64(const struct riscv_iommu_device *iommu,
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

/* Write DDTP and wait for the IOMMU to have processed it. */
static int riscv_iommu_write_ddtp(const struct riscv_iommu_device *iommu,
                                  uint64_t ddtp)
{
    s_time_t deadline = NOW() + RISCV_IOMMU_TIMEOUT;

    iommu_write64(iommu, RISCV_IOMMU_REG_DDTP, ddtp);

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
 * Wait for the IOMMU not to be busy with a write to qcsr, as qcsr mustn't be
 * written again before, and return its value then. A busy bit that never
 * clears means a hung IOMMU: it isn't recovered.
 */
static int riscv_iommu_qcsr_wait_idle(const struct riscv_iommu_device *iommu,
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

/*
 * Wait for cqh, the index of the next command the IOMMU will fetch, to reach
 * idx. On an error the IOMMU stops processing the queue until the error is
 * cleared: the wait then times out.
 */
static int riscv_iommu_cmdq_poll_head(const struct riscv_iommu_device *iommu,
                                      unsigned int idx)
{
    s_time_t deadline = NOW() + RISCV_IOMMU_TIMEOUT;

    while ( (iommu_read32(iommu, RISCV_IOMMU_REG_CQH) &
             iommu->cmdq.mask) != idx )
    {
        if ( NOW() > deadline )
            return -ETIMEDOUT;

        cpu_relax();
    }

    return 0;
}

/* Write a command to the queue, which must have a free slot. */
static void riscv_iommu_cmdq_write(struct riscv_iommu_device *iommu,
                                   const struct riscv_iommu_command *cmd)
{
    struct riscv_iommu_queue *q = &iommu->cmdq;

    ((struct riscv_iommu_command *)q->base)[q->tail] = *cmd;
    q->tail = (q->tail + 1) & q->mask;

    /* writel() orders the command write before the doorbell. */
    iommu_write32(iommu, RISCV_IOMMU_REG_CQT, q->tail);
}

/*
 * An IOFENCE.C on its own, in the empty queue, checks that the IOMMU fetches
 * and executes commands: cqon doesn't mean that it can.
 */
static int riscv_iommu_cmdq_check(struct riscv_iommu_device *iommu)
{
    struct riscv_iommu_command fence;
    int rc;

    riscv_iommu_cmd_iofence(&fence);
    riscv_iommu_cmdq_write(iommu, &fence);

    rc = riscv_iommu_cmdq_poll_head(iommu, iommu->cmdq.tail);
    if ( rc )
        iommu_err(iommu, "command queue not processed (cqcsr %#x)\n",
                  iommu_read32(iommu, RISCV_IOMMU_REG_CQCSR));

    return rc;
}

/* Queues */

/*
 * Write qcsr once the IOMMU isn't busy with a previous write, wait for it to
 * have processed this one, then check that the queue is on if enabled, off
 * otherwise.
 */
static int riscv_iommu_write_qcsr(const struct riscv_iommu_device *iommu,
                                  unsigned int qcsr, uint32_t val)
{
    uint32_t csr;
    bool active;
    int rc;

    rc = riscv_iommu_qcsr_wait_idle(iommu, qcsr, &csr);
    if ( rc )
        return rc;

    iommu_write32(iommu, qcsr, val);

    rc = riscv_iommu_qcsr_wait_idle(iommu, qcsr, &csr);
    if ( rc )
        return rc;

    active = !!(csr & RISCV_IOMMU_QUEUE_ACTIVE);

    return (active == !!(val & RISCV_IOMMU_QUEUE_EN)) ? 0 : -EIO;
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
static int riscv_iommu_queue_enable(struct riscv_iommu_device *iommu,
                                    struct riscv_iommu_queue *q,
                                    unsigned int order, size_t entry_size,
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

    if ( riscv_iommu_write_qcsr(iommu, qcsr, RISCV_IOMMU_QUEUE_EN) )
    {
        iommu_err(iommu, "%s queue doesn't become active\n", name);
        riscv_iommu_queue_disable(iommu, q, qb, qcsr, name);
        return -EIO;
    }

    iommu_dbg(iommu, "%s queue: %u entries\n", name, q->mask + 1);

    return 0;
}

static int riscv_iommu_domain_init(struct domain *d)
{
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
}

static const struct iommu_ops riscv_iommu_ops = {
    .page_sizes = PAGE_SIZE_4K,
    .init = riscv_iommu_domain_init,
    .hwdom_init = arch_iommu_hwdom_init,
    .teardown = riscv_iommu_domain_teardown,
};

/* Probe */

static int riscv_iommu_hw_init(struct riscv_iommu_device *iommu)
{
    const struct dt_device_node *np = dev_to_dt(iommu->dev);
    const uint32_t fctl_le64 = RISCV_IOMMU_FCTL_BE | RISCV_IOMMU_FCTL_GXL;
    unsigned int version, pas;
    uint64_t ddtp;
    uint32_t cells;

    if ( !dt_property_read_u32(np, "#iommu-cells", &cells) || cells != 1 )
    {
        iommu_err(iommu, "missing or invalid #iommu-cells\n");
        return -EINVAL;
    }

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

    /*
     * The P2M, the memory of the guests and the data structures of the
     * IOMMU may be anywhere in the RAM: the IOMMU has to reach all of it.
     */
    pas = MASK_EXTR(iommu->caps, RISCV_IOMMU_CAP_PAS);
    if ( pas < PADDR_BITS && pfn_to_paddr(max_page) > BIT(pas, ULL) )
    {
        iommu_err(iommu,
                  "%u-bit physical addresses don't cover the RAM (up to %#"PRIpaddr")\n",
                  pas, pfn_to_paddr(max_page) - 1);
        return -ENODEV;
    }

    /*
     * Changing fctl while the IOMMU isn't Off or while its queues are
     * enabled is UNSPECIFIED: turn off an IOMMU left in Bare mode, refuse
     * one left translating or with its queues enabled.
     */
    ddtp = iommu_read64(iommu, RISCV_IOMMU_REG_DDTP);
    switch ( MASK_EXTR(ddtp, RISCV_IOMMU_DDTP_MODE) )
    {
    case RISCV_IOMMU_DDTP_MODE_OFF:
        break;

    case RISCV_IOMMU_DDTP_MODE_BARE:
        if ( riscv_iommu_write_ddtp(iommu, MASK_INSR(RISCV_IOMMU_DDTP_MODE_OFF,
                                                     RISCV_IOMMU_DDTP_MODE)) )
            return -EIO;
        break;

    default:
        iommu_err(iommu, "left translating (ddtp %#"PRIx64")\n", ddtp);
        return -EBUSY;
    }

    if ( (iommu_read32(iommu, RISCV_IOMMU_REG_CQCSR) |
          iommu_read32(iommu, RISCV_IOMMU_REG_FQCSR) |
          iommu_read32(iommu, RISCV_IOMMU_REG_PQCSR)) &
         (RISCV_IOMMU_QUEUE_EN | RISCV_IOMMU_QUEUE_ACTIVE |
          RISCV_IOMMU_QUEUE_BUSY) )
    {
        iommu_err(iommu, "left with its queues enabled\n");
        return -EBUSY;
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

    iommu_info(iommu, "caps %#"PRIx64" (PAS %u bits)\n", iommu->caps, pas);

    return 0;
}

static void riscv_iommu_free(struct riscv_iommu_device *iommu)
{
    riscv_iommu_queue_disable(iommu, &iommu->cmdq, RISCV_IOMMU_REG_CQB,
                              RISCV_IOMMU_REG_CQCSR, "command");

    if ( iommu->regs )
        iounmap(iommu->regs);

    xfree(iommu);
}

static int __init riscv_iommu_probe(struct dt_device_node *np)
{
    struct riscv_iommu_device *iommu;
    paddr_t addr, size;
    int rc;

    iommu = xzalloc(struct riscv_iommu_device);
    if ( !iommu )
        return -ENOMEM;

    iommu->dev = dt_to_dev(np);

    rc = dt_device_get_paddr(np, 0, &addr, &size);
    if ( rc )
    {
        iommu_err(iommu, "invalid registers\n");
        goto fail;
    }

    iommu->regs = ioremap(addr, size);
    if ( !iommu->regs )
    {
        iommu_err(iommu, "unable to map registers\n");
        rc = -ENOMEM;
        goto fail;
    }

    rc = riscv_iommu_hw_init(iommu);
    if ( rc )
        goto fail;

    rc = riscv_iommu_queue_enable(iommu, &iommu->cmdq,
                                  CONFIG_RISCV_IOMMU_CQ_ORDER,
                                  sizeof(struct riscv_iommu_command),
                                  RISCV_IOMMU_REG_CQB, RISCV_IOMMU_REG_CQT,
                                  RISCV_IOMMU_REG_CQCSR, "command");
    if ( rc )
        goto fail;

    rc = riscv_iommu_cmdq_check(iommu);
    if ( rc )
        goto fail;

    iommu_info(iommu, "initialized\n");

    return 0;

 fail:
    riscv_iommu_free(iommu);
    return rc;
}

static const struct dt_device_match riscv_iommu_dt_match[] __initconst = {
    DT_MATCH_COMPATIBLE("riscv,iommu"),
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
