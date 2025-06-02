/* SPDX-License-Identifier: GPL-2.0-only */

#include <xen/fdt-kernel.h>
#include <xen/init.h>

int __init make_arch_nodes(struct kernel_info *kinfo)
{
    /* No RISC-V specific nodes need to be made, at the moment. */

    return 0;
}
