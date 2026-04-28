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
#include <xen/fdt-kernel.h>
#include <xen/libfdt/libfdt.h>
#include <xen/sched.h>
#include <xen/xvmalloc.h>

#include <asm/aia.h>
#include <asm/imsic.h>
#include <asm/intc.h>
#include <asm/vaplic.h>

#include "aplic-priv.h"

#define VAPLIC_COMPATIBLE "riscv,aplic"
#define VAPLIC_NUM_SOURCES 96

#define FDT_VAPLIC_INT_CELLS 2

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

static int __init cf_check vaplic_make_domu_dt_node(struct kernel_info *kinfo)
{
    int res = 0;
    void *fdt = kinfo->fdt;
    unsigned int msi_parent_phandle;
    char vaplic_name[128];
    paddr_t aplic_addr = GUEST_APLIC_S_BASE;
    paddr_t aplic_size = APLIC_SIZE(kinfo->bd.d->max_vcpus);
    const __be32 reg[] = {
        cpu_to_be32(aplic_addr >> 32),
        cpu_to_be32(aplic_addr),
        cpu_to_be32(aplic_size >> 32),
        cpu_to_be32(aplic_size),
    };
    struct vintc *vintc = kinfo->bd.d->arch.vintc;

    res = snprintf(vaplic_name, sizeof(vaplic_name), "/soc/aplic@%x",
                   GUEST_APLIC_S_BASE);
    if ( res >= sizeof(vaplic_name) )
    {
        dprintk(XENLOG_DEBUG, "vaplic name is truncated\n");
        return -ENOBUFS;
    }

    res = vimsic_make_domu_dt_node(kinfo, &msi_parent_phandle);
    if ( res )
        return res;

    res = fdt_begin_node(fdt, vaplic_name);
    if ( res )
        return res;

    res = fdt_property_cell(fdt, "#interrupt-cells", FDT_VAPLIC_INT_CELLS);
    if ( res )
        return res;

    res = fdt_property(fdt, "reg", reg, sizeof(reg));
    if ( res )
        return res;

    res = fdt_property_cell(fdt, "riscv,num-sources", vintc->irq_nums);
    if ( res )
        return res;

    res = fdt_property(fdt, "interrupt-controller", NULL, 0);
    if ( res )
        return res;

    res = fdt_property_string(fdt, "compatible", VAPLIC_COMPATIBLE);
    if ( res )
        return res;

    res = fdt_property_cell(fdt, "msi-parent", msi_parent_phandle);
    if ( res )
        return res;

    res = fdt_property_cell(fdt, "phandle", kinfo->phandle_intc);
    if ( res )
        return res;

    return fdt_end_node(fdt);
}

static const struct vintc_init_ops __initdata init_ops = {
    .make_domu_dt_node = vaplic_make_domu_dt_node,
};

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
    d->arch.vintc->init_ops = &init_ops;

    vaplic->regs.domaincfg = APLIC_DOMAINCFG_IE | APLIC_DOMAINCFG_DM |
                             APLIC_DOMAINCFG_RO80;

    d->arch.vintc->irq_nums = min(intc_irq_nums(),
                                  VAPLIC_NUM_SOURCES + 0U);

    return 0;
}

void __init domain_vaplic_deinit(struct domain *d)
{
    struct vaplic *vaplic = to_vaplic(d);

    xvfree(vaplic);
}
