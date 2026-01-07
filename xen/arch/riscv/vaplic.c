/* SPDX-License-Identifier: MIT */
/*
 * xen/arch/riscv/vaplic.c
 *
 * Virtual RISC-V Advanced Platform-Level Interrupt Controller support
 *
 * Copyright (c) Microchip.
 * Copyright (c) Vates
 */

#include <xen/errno.h>
#include <xen/sched.h>
#include <xen/xvmalloc.h>

#include <asm/aia.h>
#include <asm/imsic.h>
#include <asm/intc.h>
#include <asm/vaplic.h>

#include "aplic-priv.h"

static int __init cf_check vcpu_vaplic_init(struct vcpu *v)
{
    int rc = 0;

    rc = vcpu_imsic_init(v);
    if ( rc )
        return rc;

    imsic_set_guest_file_id(v, vgein_assign(v));

    return rc;
}

static const struct vintc_ops vaplic_ops = {
    .vcpu_init = vcpu_vaplic_init,
};

static struct vintc * __init vaplic_alloc(void)
{
    struct vaplic *v = NULL;

    v = xvzalloc(struct vaplic);
    if ( !v )
        return NULL;

    return &v->base;
}

int __init domain_vaplic_init(struct domain *d)
{
    int ret = 0;

    d->arch.vintc = vaplic_alloc();
    if ( !d->arch.vintc )
    {
        ret = -ENOMEM;
        goto fail;
    }

    d->arch.vintc->ops = &vaplic_ops;
    to_vaplic(d->arch.vintc)->regs.domaincfg =
        APLIC_DOMAINCFG_IE | APLIC_DOMAINCFG_DM;

 fail:
    return ret;
}

void __init domain_vaplic_deinit(struct domain *d)
{
    struct vaplic *vaplic = to_vaplic(d->arch.vintc);

    XVFREE(vaplic);
}
