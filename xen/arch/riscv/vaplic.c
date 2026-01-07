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

#define VAPLIC_NUM_SOURCES 96

static int cf_check vcpu_vaplic_init(struct vcpu *v)
{
    int rc = 0;
    unsigned int vgein_id;

    rc = vcpu_imsic_init(v);
    if ( rc )
        return rc;

    if ( !(vgein_id = vgein_assign(v)) )
    {
        printk("Software interrupt files aren't supported\n");
        rc = -EOPNOTSUPP;
        goto fail;
    }

    imsic_set_guest_file_id(v, vgein_id);

    return rc;

 fail:
    vcpu_imsic_deinit(v);

    return rc;
}

static const struct vintc_ops vintc_ops = {
    .vcpu_init = vcpu_vaplic_init,
};

int __init domain_vaplic_init(struct domain *d)
{
    struct vaplic *vaplic = xvzalloc(struct vaplic);

    if ( !vaplic )
        return -ENOMEM;

    d->arch.vintc = &vaplic->vintc;
    d->arch.vintc->ops = &vintc_ops;

    vaplic->regs.domaincfg = APLIC_DOMAINCFG_IE | APLIC_DOMAINCFG_DM;

    d->arch.vintc->irq_nums = min(intc_irq_nums(),
                                  VAPLIC_NUM_SOURCES + 0U);


    return 0;
}

void __init domain_vaplic_deinit(struct domain *d)
{
    struct vaplic *vaplic = to_vaplic(d);

    xvfree(vaplic);
}
