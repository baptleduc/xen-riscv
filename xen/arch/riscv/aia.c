/* SPDX-License-Identifier: GPL-2.0-only */

#include <xen/errno.h>
#include <xen/init.h>
#include <xen/sections.h>
#include <xen/types.h>

#include <asm/cpufeature.h>

static bool __ro_after_init is_aia_available;

bool aia_available(void)
{
    return is_aia_available;
}

int __init aia_init(void)
{
    if ( !riscv_isa_extension_available(NULL, RISCV_ISA_EXT_ssaia) )
        return -ENODEV;

    is_aia_available = true;

    return 0;
}
