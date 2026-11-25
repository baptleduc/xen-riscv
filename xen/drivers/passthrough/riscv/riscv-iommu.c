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
#include <xen/sizes.h>
#include <xen/vmap.h>
#include <xen/xvmalloc.h>

#include <asm/device.h>
#include <asm/io.h>

#include "riscv-iommu.h"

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

static uint64_t iommu_read64(const struct riscv_iommu_device *iommu,
                             unsigned int off)
{
    /* RV32 has no 8-byte accesses: it would need two 4-byte ones. */
    BUILD_BUG_ON(!IS_ENABLED(CONFIG_RISCV_64));

    return readq(iommu->regs + off);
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

static void riscv_iommu_free(struct riscv_iommu_device *iommu)
{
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

    if ( !dt_property_read_u32(np, "#iommu-cells", &cells) || cells != 1 )
    {
        iommu_err(iommu, "missing or invalid #iommu-cells\n");
        rc = -EINVAL;
        goto fail;
    }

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

    /* The driver can't be used yet: go on without the IOMMU. */
    iommu_info(iommu, "not usable yet\n");
    rc = -ENODEV;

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
