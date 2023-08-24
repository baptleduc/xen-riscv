/*
 * xen/arch/riscv/gic.c
 *
 * Generic Interrupt Controler
 *
 * (c) 2023 Microchip Technology Inc.
 *
 */

#include <xen/types.h>
#include <xen/sched.h>
#include <asm/setup.h>
#include <asm/gic.h>
#include <asm/vplic.h>
#include <asm/vaplic.h>

static const struct gic_hw_operations *gic_hw_ops;

int gic_make_hwdom_dt_node(const struct domain *d,
                           const struct dt_device_node *gic,
                           void *fdt)
{
    ASSERT(gic == dt_interrupt_controller);
    return gic_hw_ops->make_dom_dt_node(d, gic, fdt);
}

int gic_make_domu_dt_node(const struct domain *d, void *fdt)
{
    return gic_hw_ops->make_dom_dt_node(d, gic_hw_ops->info->node, fdt);
}

void gic_ops_register(const struct gic_hw_operations *ops)
{
    gic_hw_ops = ops;
}

static void __init gic_dt_preinit(void)
{
    int rc;
    struct dt_device_node *node;
    uint8_t num_gics = 0;

    dt_for_each_device_node( dt_host, node )
    {
        if ( !dt_get_property(node, "interrupt-controller", NULL) )
            continue;

        if ( !dt_get_parent(node) )
            continue;

        rc = device_init(node, DEVICE_GIC, NULL);
        if ( !rc )
        {
            num_gics++;
            break;
        }
    }
    if ( !num_gics )
        panic("Unable to find a compatible GIC in the device tree\n");
    if ( num_gics != 1 )
        panic("found multiple compatible GIC in the device tree\n");

    /* Set the GIC as the primary interrupt controller */
    dt_interrupt_controller = node;
    dt_device_set_used_by(node, DOMID_XEN);
}

void __init gic_init(void)
{
    if ( gic_hw_ops->init() )
        panic("Failed to initialize the GIC drivers\n");
}

void __init gic_preinit(void)
{
    // if ( acpi_disabled )
        gic_dt_preinit();
    // else
    //     panic("ACPI not supported\n");
}

struct vgic* gic_alloc_vgic(struct vcpu *vcpu) {
    struct vgic *v;
    switch(gic_hw_ops->info->hw_version) {
        case GIC_APLIC:
            v = &vaplic_alloc(vcpu)->base;
            break;
        case GIC_PLIC:
            v = &vplic_alloc(vcpu)->base;
            break;
        default:
            return NULL;
    }
    v->info = gic_hw_ops->info;
    /* phandle will be updated during the dom0/domU creation */
    return v;
}

void gic_free_vgic(struct vgic *v) {
    switch(gic_hw_ops->info->hw_version) {
        case GIC_APLIC:
            vaplic_free(to_vaplic(v));
            break;
        case GIC_PLIC:
            break;
        default:
           panic("Unsupported free of gic\n"); 
    }
}