/* SPDX-License-Identifier: GPL-2.0-only */

#include <xen/bug.h>
#include <xen/device_tree.h>
#include <xen/errno.h>
#include <xen/fdt-kernel.h>
#include <xen/init.h>
#include <xen/sched.h>

#include <asm/vsbi-uart.h>

int __init init_vuart(struct domain *d, struct kernel_info *kinfo,
                      const struct dt_device_node *node)
{
    int rc = -EINVAL;

    kinfo->arch.vsbi_uart = dt_property_read_bool(node, "vsbi_uart");

    if ( kinfo->arch.vsbi_uart )
    {
        rc = domain_vsbi_uart_init(d, NULL);
        if ( rc < 0 )
            return rc;
    }

    if ( rc )
        panic("%s: what a domain should use as an UART?\n", __func__);

    return rc;
}
