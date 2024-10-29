
#include <xen/device_tree.h>
#include <xen/init.h>
#include <xen/lib.h>

void __init intc_dt_preinit(void)
{
    struct dt_device_node *node;
    uint8_t num_gics = 0;

    dt_for_each_device_node( dt_host, node )
    {
        if ( !dt_get_property(node, "interrupt-controller", NULL) )
            continue;

        if ( !dt_get_parent(node) )
            continue;

        if ( !device_init(node, DEVICE_INTERRUPT_CONTROLLER, NULL) )
        {
            /* NOTE: Only one GIC is supported */
            num_gics = 1;
            break;
        }
    }

    if ( !num_gics )
        panic("Unable to find compatible interrupt contoller"
              "in the device tree\n");

    /* Set the interrupt controller as the primary interrupt controller */
    dt_interrupt_controller = node;
    dt_device_set_used_by(node, DOMID_XEN);
}
