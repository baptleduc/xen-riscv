#include <xen/bug.h>
#include <xen/device_tree.h>
#include <xen/errno.h>
#include <xen/init.h>
#include <xen/sched.h>

#include <public/domctl.h>

#include <asm/kernel.h>

void __init arch_create_domus(struct dt_device_node *node,
                       struct xen_domctl_createdomain *d_cfg,
                       unsigned int flags)
{
    /* Nothing to do */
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
#ifdef CONFIG_GRANT_TABLE
            .grant_opts = XEN_DOMCTL_GRANT_version(opt_gnttab_max_version),
#endif
    };

    return d_cfg;
}

void __init set_domain_type(struct domain *d, struct kernel_info *kinfo)
{
    /* Nothing to do */
}

int __init init_vuart(struct domain *d, struct kernel_info *kinfo,
                      const struct dt_device_node *node)
{
    BUG_ON("unimplemented");
    return -EINVAL;
}

int __init init_intc_phandle(struct kernel_info *kinfo, const char *name,
                             const int node_next, const void *pfdt)
{
    BUG_ON("unimplemented");
    return -EINVAL;
}

int __init make_intc_domU_node(struct kernel_info *kinfo)
{
    BUG_ON("unimplemented");
    return -EINVAL;
}

int __init make_arch_nodes(struct kernel_info *kinfo)
{
    BUG_ON("unimplemented");
    return -EINVAL;
}
