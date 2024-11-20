/* SPDX-License-Identifier: MIT */

/*
 * xen/arch/riscv/aplic.c
 *
 * RISC-V Advanced Platform-Level Interrupt Controller support
 *
 * Copyright (c) 2023-2024 Microchip.
 * Copyright (c) 2024 Vates
 */

#include <xen/device_tree.h>
#include <xen/errno.h>
#include <xen/init.h>
#include <xen/irq.h>
#include <xen/mm.h>
#include <xen/types.h>
#include <xen/vmap.h>

#include <asm/aplic.h>
#include <asm/device.h>
#include <asm/imsic.h>
#include <asm/intc.h>
#include <asm/riscv_encoding.h>

#define APLIC_DEFAULT_PRIORITY  1

static struct aplic_priv aplic;

static struct intc_info aplic_info = {
    .hw_version = INTC_APLIC,
    .node = NULL
};

static void aplic_init_hw_interrupts(void)
{
    int i;

    /* Disable all interrupts */
    for ( i = 0; i <= aplic_info.nr_irqs; i += 32 )
        aplic.regs->clrie[i] = -1U;

    /* Set interrupt type and default priority for all interrupts */
    for ( i = 1; i <= aplic_info.nr_irqs; i++ )
    {
        aplic.regs->sourcecfg[i - 1] = 0;
        aplic.regs->target[i - 1] = APLIC_DEFAULT_PRIORITY;
    }

    /* Clear APLIC domaincfg */
    aplic.regs->domaincfg = APLIC_DOMAINCFG_IE | APLIC_DOMAINCFG_DM;
}

static int __init aplic_init(void)
{
    int rc;
    dt_phandle imsic_phandle;
    uint32_t irq_range[2];
    const __be32 *prop;
    uint64_t size, paddr;
    struct dt_device_node *imsic_node;
    const struct dt_device_node *node = aplic_info.node;

    /* check for associated imsic node */
    rc = dt_property_read_u32(node, "msi-parent", &imsic_phandle);
    if ( !rc )
        panic("%s: IDC mode not supported\n", node->full_name);

    imsic_node = dt_find_node_by_phandle(imsic_phandle);
    if ( !imsic_node )
        panic("%s: unable to find IMSIC node\n", node->full_name);

    /* check imsic mode */
    rc = dt_property_read_u32_array(imsic_node, "interrupts-extended",
                                    irq_range, ARRAY_SIZE(irq_range));
    if ( rc && (rc != -EOVERFLOW) )
        panic("%s: unable to find interrupt-extended in %s node\n",
               node->full_name, imsic_node->full_name);

    if ( irq_range[1] == IRQ_M_EXT )
        /* machine mode imsic node, ignore this aplic node */
        return 0;

    rc = imsic_init(imsic_node);
    if ( rc )
        panic("%s: Failded to initialize IMSIC\n", node->full_name);

    /* Find out number of interrupt sources */
    rc = dt_property_read_u32(node, "riscv,num-sources", &aplic_info.nr_irqs);
    if ( !rc )
        panic("%s: failed to get number of interrupt sources\n",
              node->full_name);

    prop = dt_get_property(node, "reg", NULL);
    dt_get_range(&prop, node, &paddr, &size);
    if ( !paddr )
        panic("%s: first MMIO resource not found\n", node->full_name);

    aplic.paddr_start = paddr;
    aplic.paddr_end = paddr + size;
    aplic.size = size;

    aplic.regs = ioremap(paddr, size);
    if ( !aplic.regs )
        panic("%s: unable to map\n", node->full_name);

    /* Setup initial state APLIC interrupts */
    aplic_init_hw_interrupts();

    return 0;
}

static const struct intc_hw_operations aplic_ops = {
    .info                = &aplic_info,
    .init                = aplic_init,
};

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

static int __init aplic_preinit(struct dt_device_node *node, const void *dat)
{
    if ( aplic_info.node )
    {
        printk("XEN doesn't support more than one S mode APLIC\n");
        return -ENODEV;
    }

    /* don't process if APLIC node is not for S mode */
    if ( dt_get_property(node, "riscv,children", NULL) )
        return -ENODEV;

    aplic_info.node = node;

    aplic.imsic_cfg = imsic_get_config();

    dt_irq_xlate = aplic_irq_xlate;

    register_intc_ops(&aplic_ops);

    return 0;
}

static const struct dt_device_match aplic_dt_match[] __initconst =
{
    DT_MATCH_COMPATIBLE("riscv,aplic"),
    { /* sentinel */ },
};

DT_DEVICE_START(aplic, "APLIC", DEVICE_INTERRUPT_CONTROLLER)
        .dt_match = aplic_dt_match,
        .init = aplic_preinit,
DT_DEVICE_END
