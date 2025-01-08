#include <xen/bug.h>
#include <xen/device_tree.h>
#include <xen/errno.h>
#include <xen/rangeset.h>
#include <xen/sched.h>

int map_device_irqs_to_domain(struct domain *d, struct dt_device_node *dev,
                              bool need_mapping, struct rangeset *irq_ranges)
{
    BUG_ON("unimplemented\n");
    return -EINVAL;
}