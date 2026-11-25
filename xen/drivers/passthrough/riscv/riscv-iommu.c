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
