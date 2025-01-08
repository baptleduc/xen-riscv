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
    BUG_ON("unimplemented");
}

struct xen_domctl_createdomain __init arch_xen_domctl_createdomain(void)
{
    BUG_ON("unimplemented");
    return (struct xen_domctl_createdomain ){0};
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
