#include <xen/bootfdt.h>
#include <xen/bug.h>
#include <xen/errno.h>
#include <xen/init.h>
#include <xen/sched.h>

#include <asm/kernel.h>

int __init construct_domain(struct domain *d, struct kernel_info *kinfo)
{
    BUG_ON("unimplemented");
    return -EINVAL;
}

int __init make_cpus_node(const struct domain *d, void *fdt)
{
    BUG_ON("unimplemented");
    return -EINVAL;
}

int __init make_chosen_node(const struct kernel_info *kinfo)
{
    BUG_ON("unimplemented");
    return -EINVAL;
}

int __init make_memory_node(const struct kernel_info *kinfo, int addrcells,
                            int sizecells, const struct membanks *mem)
{
    BUG_ON("unimplemented");
    return -EINVAL;
}

int __init make_timer_node(const struct kernel_info *kinfo)
{
    BUG_ON("unimplemented");
    return -EINVAL;
}

int __init make_hypervisor_node(struct domain *d,
                                const struct kernel_info *kinfo,
                                int addrcells, int sizecells)
{
    BUG_ON("unimplemented");
    return -EINVAL;
}