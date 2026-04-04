/* SPDX-License-Identifier: GPL-2.0 */
/*
 * xen/include/asm-riscv/iommu_fwspec.h
 *
 * Contains a common structure to hold the per-device firmware data and
 * declaration of functions used to maintain that data
 *
 * Based on Linux's iommu_fwspec support you can find at:
 *    include/linux/iommu.h
 *
 * Copyright (C) 2026, Baptiste Le Duc <baptiste.leduc@etik.com>
 */

#ifndef __ARCH_ARM_IOMMU_FWSPEC_H__
#define __ARCH_ARM_IOMMU_FWSPEC_H__

/* per-device IOMMU instance data */
struct iommu_fwspec {
    /* this device's IOMMU */
    struct device *iommu_dev;
    /* IOMMU driver private data for this device */
    void *iommu_priv;
    /* number of associated device IDs */
    unsigned int num_ids;
    /* IDs which this device may present to the IOMMU */
    uint32_t ids[];
};

int iommu_fwspec_init(struct device *dev, struct device *iommu_dev);
void iommu_fwspec_free(struct device *dev);

static inline struct iommu_fwspec *dev_iommu_fwspec_get(struct device *dev)
{
    return dev->iommu_fwspec;
}

static inline void dev_iommu_fwspec_set(struct device *dev,
                                        struct iommu_fwspec *fwspec)
{
    dev->iommu_fwspec = fwspec;
}

#endif /* __ARCH_RISCV_IOMMU_FWSPEC_H__ */

/*
 * Local variables:
 * mode: C
 * c-file-style: "BSD"
 * c-basic-offset: 4
 * tab-width: 4
 * indent-tabs-mode: nil
 * End:
 */
