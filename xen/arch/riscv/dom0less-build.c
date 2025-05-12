/* SPDX-License-Identifier: GPL-2.0-only */

#include <xen/device_tree.h>
#include <xen/fdt-kernel.h>
#include <xen/init.h>
#include <xen/libfdt/libfdt.h>
#include <xen/sched.h>

#include <asm/intc.h>
#include <asm/vsbi-uart.h>

int __init init_vuart(struct domain *d, struct kernel_info *kinfo,
                      const struct dt_device_node *node)
{
    int rc = 0;

    kinfo->arch.vsbi_uart = dt_property_read_bool(node, "vsbi_uart");

    if ( kinfo->arch.vsbi_uart )
    {
        rc = domain_vsbi_uart_init(d, NULL);
        if ( rc < 0 )
            return rc;
    }

    return rc;
}

int __init init_intc_phandle(struct kernel_info *kinfo, const char *name,
                             const int node_next, const void *pfdt)
{
    if ( dt_node_cmp(name, "intc") == 0 )
    {
        uint32_t phandle_intc = fdt_get_phandle(pfdt, node_next);

        if ( phandle_intc != 0 )
            kinfo->phandle_intc = phandle_intc;

        return 0;
    }

    return 1;
}

int __init make_intc_domU_node(struct kernel_info *kinfo)
{
    intc_make_domu_dt_node(kinfo);

    return 0;
}

int __init make_arch_nodes(struct kernel_info *kinfo)
{
    /* No RISC-V specific nodes need to be made, at the moment. */

    return 0;
}

void __init set_domain_type(struct domain *d, struct kernel_info *kinfo)
{
    /* Nothing to do */
}

int __init arch_parse_dom0less_node(struct dt_device_node *node,
                                    struct boot_domain *bd)
{
    /* Nothing to do */
    return 0;
}

int __init arch_handle_passthrough_prop(struct kernel_info *kinfo,
                                        struct dt_device_node *node)
{
    return 0;
}
