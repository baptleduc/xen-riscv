/* SPDX-License-Identifier: GPL-2.0-only */

#include <xen/bug.h>
#include <xen/errno.h>
#include <xen/init.h>
#include <xen/sections.h>
#include <xen/sched.h>
#include <xen/types.h>

#include <asm/cpufeature.h>

static bool __ro_after_init _aia_usable;

bool aia_usable(void)
{
    return _aia_usable;
}

void __init aia_init(void)
{
    if ( !riscv_isa_extension_available(NULL, RISCV_ISA_EXT_ssaia) )
        return;

    _aia_usable = true;
}

unsigned int vgein_assign(struct vcpu *v)
{
    BUG_ON("unimplemented\n");

    return 0;
}

void vgein_release(struct vcpu *v, unsigned int vgein_id, unsigned long cpu)
{
    BUG_ON("unimplemented\n");
}
