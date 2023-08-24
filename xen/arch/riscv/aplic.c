/*
 * xen/arch/riscv/aplic.c
 *
 * RISC-V Advanced Platform-Level Interrupt Controller support
 *
 * Copyright (c) 2023 Microchip.
 *
 */

#include <xen/init.h>
#include <xen/errno.h>
#include <xen/vmap.h>
#include <xen/irq.h>
#include <xen/sched.h>
#include <xen/libfdt/libfdt.h>

#include <asm/device.h>
#include <asm/gic.h>
#include <asm/imsic.h>
#include <asm/aplic.h>

#define APLIC_DEFAULT_PRIORITY		1

static struct gic_info aplic_info = {
    .hw_version = GIC_INVALID,
    .node = NULL,
    .private = NULL
};

static void aplic_init_hw_interrupts(struct aplic_priv *priv)
{
    int i;

    /* Disable all interrupts */
    for (i = 0; i <= priv->nr_irqs; i += 32) {
        priv->regs->clrie[i] = -1U;
    }

    /* Set interrupt type and default priority for all interrupts */
    for (i = 1; i <= priv->nr_irqs; i++) {
        priv->regs->sourcecfg[i - 1] = 0;
        priv->regs->target[i - 1] = APLIC_DEFAULT_PRIORITY;
    }

    /* Clear APLIC domaincfg */
    priv->regs->domaincfg = APLIC_DOMAINCFG_IE | APLIC_DOMAINCFG_DM;
}

static int aplic_irq_xlate(const uint32_t *intspec, unsigned int intsize,
                   unsigned int *out_hwirq,
                   unsigned int *out_type)
{
    if ( intsize < 2 )
        return -EINVAL;

    /* Mapping 1:1 */
    *out_hwirq = intspec[0];

    if ( out_type )
        *out_type = intspec[1] & IRQ_TYPE_SENSE_MASK;

    return 0;
}

static int aplic_setup_msi(
    struct aplic_priv *priv,
    const struct dt_device_node *node)
{
    struct aplic_msicfg *mc = &priv->msicfg;
    const struct imsic_global_config *imsic_global;

    /*
     * The APLIC outgoing MSI config registers assume target MSI
     * controller to be RISC-V AIA IMSIC controller.
     */
    imsic_global = imsic_get_global_config();
    if (!imsic_global) {
        printk(XENLOG_ERR "%s: IMSIC global config not found\n",
            node->full_name);
        return -ENODEV;
    }

    /* Find number of guest index bits (LHXS) */
    mc->lhxs = imsic_global->guest_index_bits;
    if (APLIC_xMSICFGADDRH_LHXS_MASK < mc->lhxs) {
        printk(XENLOG_ERR "%s: IMSIC guest index bits big for APLIC LHXS\n",
            node->full_name);
        return -EINVAL;
    }

    /* Find number of HART index bits (LHXW) */
    mc->lhxw = imsic_global->hart_index_bits;
    if (APLIC_xMSICFGADDRH_LHXW_MASK < mc->lhxw) {
        printk(XENLOG_ERR "%s: IMSIC hart index bits big for APLIC LHXW\n",
            node->full_name);
        return -EINVAL;
    }

    /* Find number of group index bits (HHXW) */
    mc->hhxw = imsic_global->group_index_bits;
    if (APLIC_xMSICFGADDRH_HHXW_MASK < mc->hhxw) {
        printk(XENLOG_ERR "%s: IMSIC group index bits big for APLIC HHXW\n",
            node->full_name);
        return -EINVAL;
    }

    /* Find first bit position of group index (HHXS) */
    mc->hhxs = imsic_global->group_index_shift;
    if (mc->hhxs < (2 * APLIC_xMSICFGADDR_PPN_SHIFT)) {
        printk(XENLOG_ERR "%s: IMSIC group index shift should be >= %d\n",
            node->full_name, 2 * APLIC_xMSICFGADDR_PPN_SHIFT);
        return -EINVAL;
    }
    mc->hhxs -= (2 * APLIC_xMSICFGADDR_PPN_SHIFT);
    if (APLIC_xMSICFGADDRH_HHXS_MASK < mc->hhxs) {
        printk(XENLOG_ERR "%s: IMSIC group index shift big for APLIC HHXS\n",
            node->full_name);
        return -EINVAL;
    }

    /* Compute PPN base */
    mc->base_ppn = imsic_global->base_addr >> APLIC_xMSICFGADDR_PPN_SHIFT;
    mc->base_ppn &= ~APLIC_xMSICFGADDR_PPN_HART(mc->lhxs);
    mc->base_ppn &= ~APLIC_xMSICFGADDR_PPN_LHX(mc->lhxw, mc->lhxs);
    mc->base_ppn &= ~APLIC_xMSICFGADDR_PPN_HHX(mc->hhxw, mc->hhxs);

    /* Use all possible CPUs as lmask */
    /* TODO: SMP implement mask for harts */

    return 0;
}

static int __init aplic_init(void)
{
    int rc, err;
    u32 phandle, irq_range[2];
    const __be32 *prop;
    uint64_t size, paddr = 0;
    struct aplic_priv *priv;
    const struct dt_device_node *node = aplic_info.node;
    struct dt_device_node *imsic_node = NULL;

    /* check for associated imsic node */
    rc = dt_property_read_u32(node, "msi-parent", &phandle);
    if (!rc) {
        printk(XENLOG_ERR "%s: APLIC wired mode not supported\n", node->full_name);
        return -EINVAL;
    }

    imsic_node = dt_find_node_by_phandle(phandle);
    if (!imsic_node) {
        printk(XENLOG_ERR "%s: unable to find IMSIC node\n", node->full_name);
        return -EINVAL;
    }

    /* check imsic mode */
    rc = dt_property_read_u32_array(imsic_node, "interrupts-extended", irq_range,
                                     ARRAY_SIZE(irq_range));
    if (rc && (rc != -EOVERFLOW)) {
        printk(XENLOG_ERR "%s: unable to find interrupt-extended in %s node\n",
            node->full_name, imsic_node->full_name);
        return -EINVAL;
    }
    if (irq_range[1] == IRQ_M_EXT) {
        /* machine mode imsic node, ignore this aplic node */
        return 0;
    }

    rc = imsic_parse_node(imsic_node);
    if(rc) {
        printk(XENLOG_ERR "%s: Failded to initialize IMSIC\n", node->full_name);
        return -EINVAL;
    }

    priv = xzalloc(struct aplic_priv);
    if (!priv) {
        return -ENOMEM;
    }
    aplic_info.private = (void*) priv;

    /* Find out number of interrupt sources */
    rc = dt_property_read_u32(node, "riscv,num-sources", &priv->nr_irqs);
    if (!rc) {
        printk(XENLOG_ERR "%s: failed to get number of interrupt sources\n",
            node->full_name);
        err = -EINVAL;
        goto aplic_dev_dt_preinit_err1;
    }

    prop = dt_get_property(node, "reg", NULL);
    dt_get_range(&prop, node, &paddr, &size);
    if (!paddr) {
        printk(XENLOG_ERR "%s: first MMIO resource not found\n", node->full_name);
        err = -EINVAL;
        goto aplic_dev_dt_preinit_err1;
    }
    priv->paddr_start = paddr;
    priv->paddr_end = paddr + size;

    priv->regs = ioremap(paddr, size);
    if ( !priv->regs )
        panic("%s: unable to map\n", node->full_name);

    /* Setup initial state APLIC interrupts */
    aplic_init_hw_interrupts(priv);

    /* Setup IDCs or MSIs */
    rc = dt_property_read_bool(node, "msi-parent");
    if (!rc) {
        /* only MSI support */
        /* @@@@ TODO: implement IDC */
        panic("%s: IDC mode not supported\n", node->full_name);
    } else {
        aplic_setup_msi(priv, node);
    }

    return 0;

aplic_dev_dt_preinit_err1:
    xfree(priv);
    return err;
}

static void aplic_irq_enable(struct irq_desc *desc)
{ 
    printk(XENLOG_WARNING "WARNING !!! TODO: implement %s\n", __func__);
}

static void aplic_irq_disable(struct irq_desc *desc)
{
    printk(XENLOG_WARNING "WARNING !!! TODO: implement %s\n", __func__);
}

static int __init aplic_secondary_cpu_init(void)
{
    printk(XENLOG_WARNING "WARNING !!! TODO: implement %s\n", __func__);
    return 0;
}

static void aplic_save_state(struct vcpu *v)
{
    printk(XENLOG_WARNING "WARNING !!! TODO: implement %s\n", __func__);
}

static void aplic_restore_state(const struct vcpu *v)
{
    printk(XENLOG_WARNING "WARNING !!! TODO: implement %s\n", __func__);
}

static void aplic_dump_state(const struct vcpu *v)
{
    printk(XENLOG_WARNING "WARNING !!! TODO: implement %s\n", __func__);
}

static void aplic_eoi_irq(struct irq_desc *irqd)
{
    printk(XENLOG_WARNING "WARNING !!! TODO: implement %s\n", __func__);
}

static void aplic_dir_irq(struct irq_desc *irqd)
{
    printk(XENLOG_WARNING "WARNING !!! TODO: implement %s\n", __func__);
}

static unsigned int aplic_read_irq(void)
{
   printk(XENLOG_WARNING "WARNING !!! TODO: implement %s\n", __func__);
   return 0;
}

static void aplic_set_active_state(struct irq_desc *irqd, bool active)
{
    printk(XENLOG_WARNING "WARNING !!! TODO: implement %s\n", __func__);
}

static void aplic_set_pending_state(struct irq_desc *irqd, bool pending)
{
    printk(XENLOG_WARNING "WARNING !!! TODO: implement %s\n", __func__);
}

static void aplic_set_irq_type(struct irq_desc *desc, unsigned int type)
{
    printk(XENLOG_WARNING "WARNING !!! TODO: implement %s\n", __func__);
}

static void aplic_set_irq_priority(struct irq_desc *desc,
                                   unsigned int priority)
{
    printk(XENLOG_WARNING "WARNING !!! TODO: implement %s\n", __func__);
}


static unsigned int aplic_irq_startup(struct irq_desc *desc)
{
    aplic_irq_enable(desc);
    return 0;
}

static void aplic_irq_shutdown(struct irq_desc *desc)
{
    aplic_irq_disable(desc);
}

static void aplic_irq_ack(struct irq_desc *desc)
{
    printk(XENLOG_WARNING "WARNING !!! TODO: implement %s\n", __func__);
}

static void aplic_host_irq_end(struct irq_desc *desc)
{
    /* Lower the priority */
    aplic_eoi_irq(desc);
    /* Deactivate */
    aplic_dir_irq(desc);
}

static void aplic_guest_irq_end(struct irq_desc *desc)
{
    /* Lower the priority of the IRQ */
    aplic_eoi_irq(desc);
    /* Deactivation happens in maintenance interrupt / via GICV */
}

static void aplic_irq_set_affinity(struct irq_desc *desc, const cpumask_t *cpu_mask)
{
    printk(XENLOG_WARNING "WARNING !!! TODO: implement %s\n", __func__);
}

static void aplic_disable_interface(void)
{
    printk(XENLOG_WARNING "WARNING !!! TODO: implement %s\n", __func__);
}

static bool aplic_read_pending_state(struct irq_desc *irqd)
{
    printk(XENLOG_WARNING "WARNING !!! TODO: implement %s\n", __func__);
    return 0;
}

static int aplic_make_imsic_dt_node(void *fdt,
                            const struct dt_device_node *node)
{
    u32 len, phandle;
    const __be32 *regs;
    const void *data = NULL;
    int res = 0;
    struct dt_device_node *imsic_node = NULL;

    /* check for associated imsic node */
    res = dt_property_read_u32(node, "msi-parent", &phandle);
    if (!res) {
        printk(XENLOG_ERR "%s: APLIC wired mode not supported\n", node->full_name);
        return -EINVAL;
    }

    imsic_node = dt_find_node_by_phandle(phandle);
    if (!imsic_node) {
        printk(XENLOG_ERR "%s: unable to find IMSIC node\n", node->full_name);
        return -EINVAL;
    }


    res = fdt_begin_node(fdt, imsic_node->full_name);
    if (res)
        return res;

    if(imsic_node->phandle) {
        res = fdt_property_cell(fdt, "phandle", imsic_node->phandle);
        if (res)
            return res;
    }

    data = dt_get_property(imsic_node, "#interrupt-cells", &len);
    if (!data) {
        printk("%s: Can't find '#interrupt-cells' property\n", imsic_node->full_name);
        return -FDT_ERR_XEN(ENOENT);
    }
    res = fdt_property(fdt, "#interrupt-cells", data, len);
    if (res)
        return res;

    data = dt_get_property(imsic_node, "riscv,num-ids", &len);
    if (!data) {
        printk("%s: Can't find 'riscv,num-ids' property\n", imsic_node->full_name);
        return -FDT_ERR_XEN(ENOENT);
    }
    res = fdt_property(fdt, "riscv,num-ids", data, len);
    if (res)
        return res;

    regs = dt_get_property(imsic_node, "reg", &len);
    if (!regs) {
        printk("%s: Can't find 'reg' property\n", imsic_node->full_name);
        return -FDT_ERR_XEN(ENOENT);
    }
    res = fdt_property(fdt, "reg", regs, len);
    if (res)
        return res;

    data = dt_get_property(imsic_node, "interrupts-extended", &len);
    if (!data) {
        printk("%s: Can't find 'interrupts-extended' property\n", imsic_node->full_name);
        return -FDT_ERR_XEN(ENOENT);
    }
    res = fdt_property(fdt, "interrupts-extended", data, len);
    if (res)
        return res;

    data = dt_get_property(imsic_node, "compatible", &len);
    if (!data) {
        printk("%s: Can't find 'compatible' property\n", imsic_node->full_name);
        return -FDT_ERR_XEN(ENOENT);
    }
    res = fdt_property(fdt, "compatible", data, len);
    if (res)
        return res;

    data = dt_get_property(imsic_node, "riscv,num-guest-ids", &len);
    if (data) {
        res = fdt_property(fdt, "riscv,num-guest-ids", data, len);
        if (res)
            return res;
    }

    data = dt_get_property(imsic_node, "riscv,guest-index-bits", &len);
    if (data) {
        res = fdt_property(fdt, "riscv,guest-index-bits", data, len);
        if (res)
            return res;
    }

    data = dt_get_property(imsic_node, "riscv,hart-index-bits", &len);
    if (data) {
        res = fdt_property(fdt, "riscv,hart-index-bits", data, len);
        if (res)
            return res;
    }

    data = dt_get_property(imsic_node, "riscv,group-index-bits", &len);
    if (data) {
        res = fdt_property(fdt, "riscv,group-index-bits", data, len);
        if (res)
            return res;
    }

    data = dt_get_property(imsic_node, "riscv,group-index-shift", &len);
    if (data) {
        res = fdt_property(fdt, "riscv,group-index-shift", data, len);
        if (res)
            return res;
    }

    res = fdt_property(fdt, "msi-controller", NULL, 0);
    if (res)
        return res;

    res = fdt_property(fdt, "interrupt-controller", NULL, 0);
    if ( res )
        return res;

    return fdt_end_node(fdt);
}

static int aplic_make_dom_dt_node(const struct domain *d,
                                    const struct dt_device_node *aplic_node,
                                    void *fdt)
{
    u32 len;
    const __be32 *regs;
    const void *data = NULL;
    int res = 0;

    res = fdt_begin_node(fdt, aplic_node->full_name);
    if (res)
        return res;

    if (d->arch.gic_phandle != 0) {
        dt_dprintk("  Set APLIC phandle = 0x%x\n", d->arch.gic_phandle);
        res = fdt_property_cell(fdt, "phandle", d->arch.gic_phandle);
        if (res)
            return res;
    }

    data = dt_get_property(aplic_node, "#interrupt-cells", &len);
    if (!data) {
        printk("%s: Can't find '#interrupt-cells' property\n", aplic_node->full_name);
        return -FDT_ERR_XEN(ENOENT);
    }
    res = fdt_property(fdt, "#interrupt-cells", data, len);
    if (res)
        return res;

    data = dt_get_property(aplic_node, "riscv,num-sources", &len);
    if (!data) {
        printk("%s: Can't find 'riscv,num-sources' property\n", aplic_node->full_name);
        return -FDT_ERR_XEN(ENOENT);
    }
    res = fdt_property(fdt, "riscv,num-sources", data, len);
    if (res)
        return res;

    regs = dt_get_property(aplic_node, "reg", &len);
    if (!regs) {
        printk("%s: Can't find 'reg' property\n", aplic_node->full_name);
        return -FDT_ERR_XEN(ENOENT);
    }
    res = fdt_property(fdt, "reg", regs, len);
    if (res)
        return res;

    res = fdt_property(fdt, "interrupt-controller", NULL, 0);
    if ( res )
        return res;

    data = dt_get_property(aplic_node, "compatible", &len);
    if (!data) {
        printk("%s: Can't find 'compatible' property\n", aplic_node->full_name);
        return -FDT_ERR_XEN(ENOENT);
    }
    res = fdt_property(fdt, "compatible", data, len);
    if (res)
        return res;

    data = dt_get_property(aplic_node, "msi-parent", &len);
    if (data) {
        res = fdt_property(fdt, "msi-parent", data, len);
        if (res)
            return res;
    }

    res = fdt_end_node(fdt);
    if ( res )
        return res;

    return aplic_make_imsic_dt_node(fdt, aplic_node);
}

static int aplic_map_hwdom_extra_mappings(struct domain *d)
{
    printk(XENLOG_WARNING "WARNING !!! TODO: implement %s\n", __func__);
    return 0;
}

static int aplic_iomem_deny_access(struct domain *d)
{
    printk(XENLOG_WARNING "WARNING !!! TODO: implement %s\n", __func__);
    return 0;
}

static hw_irq_controller aplic_host_irq_type = {
    .typename     = "aplic",
    .startup      = aplic_irq_startup,
    .shutdown     = aplic_irq_shutdown,
    .enable       = aplic_irq_enable,
    .disable      = aplic_irq_disable,
    .ack          = aplic_irq_ack,
    .end          = aplic_host_irq_end,
    .set_affinity = aplic_irq_set_affinity,
};

static hw_irq_controller aplic_guest_irq_type = {
    .typename     = "aplic",
    .startup      = aplic_irq_startup,
    .shutdown     = aplic_irq_shutdown,
    .enable       = aplic_irq_enable,
    .disable      = aplic_irq_disable,
    .ack          = aplic_irq_ack,
    .end          = aplic_guest_irq_end,
    .set_affinity = aplic_irq_set_affinity,
};

const static struct gic_hw_operations aplic_ops = {
    .info                = &aplic_info,
    .init                = aplic_init,
    .secondary_init      = aplic_secondary_cpu_init,
    .save_state          = aplic_save_state,
    .restore_state       = aplic_restore_state,
    .dump_state          = aplic_dump_state,
    .gic_host_irq_type   = &aplic_host_irq_type,
    .gic_guest_irq_type  = &aplic_guest_irq_type,
    .eoi_irq             = aplic_eoi_irq,
    .deactivate_irq      = aplic_dir_irq,
    .read_irq            = aplic_read_irq,
    .set_active_state    = aplic_set_active_state,
    .set_pending_state   = aplic_set_pending_state,
    .set_irq_type        = aplic_set_irq_type,
    .set_irq_priority    = aplic_set_irq_priority,
    .disable_interface   = aplic_disable_interface,
    .read_pending_state  = aplic_read_pending_state,
    .make_dom_dt_node    = aplic_make_dom_dt_node,
    .map_hwdom_extra_mappings = aplic_map_hwdom_extra_mappings,
    .iomem_deny_access   = aplic_iomem_deny_access,
};

static int __init aplic_dt_preinit(struct dt_device_node *node,
                                    const void *dat)
{
    /* don't process if aplic node is not for S mode */
    if(dt_get_property(node, "riscv,children", NULL)) {
        return -ENODEV;
    }
    
    aplic_info.hw_version = GIC_APLIC;
    aplic_info.node = node;
    gic_ops_register(&aplic_ops);

    imsic_init();
    dt_irq_xlate = aplic_irq_xlate;
    return 0;
}

static const struct dt_device_match aplic_dt_match[] __initconst =
{
    DT_MATCH_COMPATIBLE("riscv,aplic"),
    { /* sentinel */ },
};

DT_DEVICE_START(aplic, "APLIC", DEVICE_GIC)
        .dt_match = aplic_dt_match,
        .init = aplic_dt_preinit,
DT_DEVICE_END
