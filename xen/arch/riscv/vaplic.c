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
#include <xen/iocap.h>
#include <xen/sched.h>
#include <xen/xvmalloc.h>

#include <asm/aia.h>
#include <asm/imsic.h>
#include <asm/intc.h>
#include <asm/vaplic.h>

#include "aplic-priv.h"

struct vaplic_priv {
    /* Contains a legal interrupts for a domain */
    uint32_t auth_irq_bmp[APLIC_NUM_REGS];
};

static bool is_irq_shared_among_domains(const struct domain *d,
                                        const unsigned int irq_num)
{
    struct domain *tmp;
    unsigned int reg_num = irq_num / APLIC_NUM_REGS;
    unsigned int bit_pos = irq_num % APLIC_NUM_REGS;

    for_each_domain ( tmp )
    {
        uint32_t *auth_irq_bmp;

        if ( tmp == d )
            continue;

        auth_irq_bmp = tmp->arch.vintc->private;

        if ( auth_irq_bmp[reg_num] & BIT(bit_pos, U) )
        {
            printk("%s: irq%d is shared between %pd and %pd\n", __func__,
                   irq_num, tmp, d);

            return true;
        }
    }

    return false;
}

int vaplic_map_device_irqs_to_domain(struct domain *d,
                                     struct dt_device_node *dev,
                                     bool need_mapping,
                                     struct rangeset *irq_ranges)
{
    unsigned int i, nirq;
    int res, irq;
    struct dt_raw_irq rirq;
    uint32_t *auth_irq_bmp = d->arch.vintc->private;
    unsigned int reg_num;

    nirq = dt_number_of_irq(dev);

    /* Give permission and map IRQs */
    for ( i = 0; i < nirq; i++ )
    {
        res = dt_device_get_raw_irq(dev, i, &rirq);
        if ( res )
        {
            printk(XENLOG_ERR "Unable to retrieve irq %u for %s\n",
                   i, dt_node_full_name(dev));
            return res;
        }

        /*
         * Don't map IRQ that have no physical meaning
         * ie: IRQ whose controller is not APLIC/IMSIC/PLIC.
         */
        if ( rirq.controller != dt_interrupt_controller )
        {
            dt_dprintk("irq %u not connected to primary controller."
                       "Connected to %s\n", i,
                       dt_node_full_name(rirq.controller));
            continue;
        }

        irq = platform_get_irq(dev, i);
        if ( irq < 0 )
        {
            printk("Unable to get irq %u for %s\n", i, dt_node_full_name(dev));
            return irq;
        }

        res = irq_permit_access(d, irq);
        if ( res )
        {
            printk(XENLOG_ERR "Unable to permit to %pd access to IRQ %u\n", d,
                   irq);
            return res;
        }

        reg_num = irq / APLIC_NUM_REGS;

        if ( is_irq_shared_among_domains(d, irq) )
        {
            printk("%s: Shared IRQ isn't supported\n", __func__);
            return -EINVAL;
        }

        auth_irq_bmp[reg_num] |= BIT(irq % APLIC_NUM_REGS, U);

        dt_dprintk("  - IRQ: %u\n", irq);

        if ( irq_ranges )
        {
            res = rangeset_add_singleton(irq_ranges, irq);
            if ( res )
                return res;
        }
    }

    return 0;
}

static int cf_check vaplic_is_access(const struct vcpu *vcpu,
                                     const unsigned long addr)
{
    const struct vaplic *vaplic = to_vaplic(vcpu->domain->arch.vintc);
    const struct aplic_priv *priv = vaplic->base.info->private;
    const paddr_t paddr_end = priv->paddr_start + priv->size;

    /* check if it is an APLIC access */
    if ( priv->paddr_start <= addr && addr < paddr_end )
        return 1;

    return 0;
}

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
    .map_device_irqs_to_domain = vaplic_map_device_irqs_to_domain,
    .is_access = vaplic_is_access,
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

    d->arch.vintc->private = xvzalloc(struct vaplic_priv);
    if ( !d->arch.vintc->private )
    {
        ret = -ENOMEM;
        goto fail;
    }

    return ret;

 fail:
    domain_vaplic_deinit(d);

    return ret;
}

void __init domain_vaplic_deinit(struct domain *d)
{
    struct vintc *vintc = d->arch.vintc;
    struct vaplic *vaplic = to_vaplic(vintc);

    XVFREE(vintc->private);
    XVFREE(vaplic);
}
