/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * RISC-V hooks of the IOMMU subsystem.
 *
 * Based on xen/drivers/passthrough/arm/iommu.c:
 * Copyright (c) 2014 Linaro Limited.
 */

#include <xen/iommu.h>
#include <xen/lib.h>

static const struct iommu_ops *__ro_after_init iommu_ops;

const struct iommu_ops *iommu_get_ops(void)
{
    return iommu_ops;
}

void __init iommu_set_ops(const struct iommu_ops *ops)
{
    BUG_ON(ops == NULL);

    if ( iommu_ops && iommu_ops != ops )
    {
        printk(XENLOG_WARNING
               "IOMMU: cannot set ops, already set to a different value\n");
        return;
    }

    iommu_ops = ops;
}

void __hwdom_init arch_iommu_check_autotranslated_hwdom(struct domain *d)
{
    /*
     * The hardware domain is either direct-mapped (GPA == MA), so its DMA
     * works without an IOMMU, or it requires one, which is checked when it
     * is created (see dom0less-bindings.c).
     */
}

int arch_iommu_domain_init(struct domain *d)
{
    return iommu_dt_domain_init(d);
}

void arch_iommu_domain_destroy(struct domain *d)
{
}

void __hwdom_init arch_iommu_hwdom_init(struct domain *d)
{
    /* Set to false options not supported on RISC-V. */
    if ( iommu_hwdom_inclusive )
        printk(XENLOG_WARNING "map-inclusive dom0-iommu option is not supported on RISC-V\n");
    iommu_hwdom_inclusive = false;
    if ( iommu_hwdom_reserved == 1 )
        printk(XENLOG_WARNING "map-reserved dom0-iommu option is not supported on RISC-V\n");
    iommu_hwdom_reserved = 0;
}

/*
 * Unlike x86, RISC-V doesn't support mem-sharing, mem-paging and log-dirty
 * (yet).
 * So there is no restriction to use the IOMMU.
 */
bool arch_iommu_use_permitted(const struct domain *d)
{
    return true;
}

/*
 * Local variables:
 * mode: C
 * c-file-style: "BSD"
 * c-basic-offset: 4
 * indent-tabs-mode: nil
 * End:
 */
