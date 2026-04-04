/* SPDX-License-Identifier: GPL-2.0 */
/*
 * xen/drivers/passthrough/riscv/iommu_fwspec.c
 *
 * Contains functions to maintain per-device firmware data
 *
 * Based on Linux's iommu_fwspec support you can find at:
 *    drivers/iommu/iommu.c
 *
 * Copyright (C) 2026, Baptiste Le Duc <baptiste.leduc@etik.com>
 */

#include <xen/iommu.h>
#include <xen/lib.h>

#include <asm/device.h>
#include <asm/iommu_fwspec.h>

int iommu_fwspec_init(struct device *dev, struct device *iommu_dev)
{
    struct iommu_fwspec *fwspec = dev_iommu_fwspec_get(dev);

    if ( fwspec )
    {
        /* We expect the device to be protected by only one IOMMU. */
        if ( fwspec->iommu_dev != iommu_dev )
            return -EINVAL;

        return 0;
    }

    /*
     * Allocate with ids[1] to avoid the re-allocation in the common case
     * where a device has a single device ID.
     */
    fwspec = xzalloc_flex_struct(struct iommu_fwspec, ids, 1);
    if ( !fwspec )
        return -ENOMEM;

    fwspec->iommu_dev = iommu_dev;
    dev_iommu_fwspec_set(dev, fwspec);

    return 0;
}

void iommu_fwspec_free(struct device *dev)
{
    struct iommu_fwspec *fwspec = dev_iommu_fwspec_get(dev);

    xfree(fwspec);
    dev_iommu_fwspec_set(dev, NULL);
}

/*
 * Local variables:
 * mode: C
 * c-file-style: "BSD"
 * c-basic-offset: 4
 * indent-tabs-mode: nil
 * End:
 */
