/* SPDX-License-Identifier: GPL-2.0-only */

#include <xen/fdt-kernel.h>
#include <xen/init.h>

#include <asm/intc.h>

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
