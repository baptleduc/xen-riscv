/* SPDX-License-Identifier: GPL-2.0-only */
/* (c) 2024 Vates */

#include <xen/bug.h>
#include <xen/err.h>
#include <xen/device_tree.h>
#include <xen/grant_table.h>
#include <xen/init.h>
#include <xen/iommu.h>
#include <xen/sched.h>

#include <public/domctl.h>

#include <asm/setup.h>

int __init construct_domU(struct domain *d,
                                 const struct dt_device_node *node)
{
    panic("%s: unimplemented\n", __func__);
    return -EOPNOTSUPP;
}

struct xen_domctl_createdomain __init arch_xen_domctl_createdomain(void)
{
    struct xen_domctl_createdomain d_cfg = {
        .flags = XEN_DOMCTL_CDF_hvm | XEN_DOMCTL_CDF_hap,
        /*
        * The default of 1023 should be sufficient for guests because
        * on RISC-V we don't bind physical interrupts to event channels.
        * The only use of the evtchn port is inter-domain communications.
        * 1023 is also the default value used in libxl.
        */
        .max_evtchn_port = 1023,
        .max_grant_frames = -1,
        .max_maptrack_frames = -1,
        .grant_opts = XEN_DOMCTL_GRANT_version(opt_gnttab_max_version),
    };

    return d_cfg;
}

void __init arch_create_domus(struct dt_device_node *node,
                              struct xen_domctl_createdomain *d_cfg,
                              unsigned int flags)
{
    /* Nothing to do */
}
