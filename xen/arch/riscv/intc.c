/* SPDX-License-Identifier: GPL-2.0-only */

#include <xen/acpi.h>
#include <xen/bug.h>
#include <xen/device_tree.h>
#include <xen/init.h>
#include <xen/irq.h>
#include <xen/lib.h>
#include <xen/sched.h>
#include <xen/spinlock.h>

#include <asm/aia.h>
#include <asm/intc.h>
#include <asm/vaplic.h>

static const struct intc_hw_operations *__ro_after_init intc_hw_ops;

void __init register_intc_ops(const struct intc_hw_operations *ops)
{
    intc_hw_ops = ops;
}

void __init intc_preinit(void)
{
    if ( acpi_disabled )
        intc_dt_preinit();
    else
        panic("ACPI interrupt controller preinit() isn't implemented\n");
}

void __init intc_init(void)
{
    aia_init();

    if ( intc_hw_ops->init() )
        panic("Failed to initialize the interrupt controller drivers\n");
}

/* desc->irq needs to be disabled before calling this function */
static void intc_set_irq_type(struct irq_desc *desc, unsigned int type)
{
    ASSERT(desc->status & IRQ_DISABLED);
    ASSERT(spin_is_locked(&desc->lock));
    ASSERT(type != IRQ_TYPE_INVALID);

    if ( intc_hw_ops->set_irq_type )
        intc_hw_ops->set_irq_type(desc, type);
}

static void intc_set_irq_priority(struct irq_desc *desc, unsigned int priority)
{
    ASSERT(spin_is_locked(&desc->lock));

    if ( intc_hw_ops->set_irq_priority )
        intc_hw_ops->set_irq_priority(desc, priority);
}

void intc_handle_external_irqs(struct cpu_user_regs *regs)
{
    intc_hw_ops->handle_interrupt(regs);
}

void intc_route_irq_to_xen(struct irq_desc *desc, unsigned int priority)
{
    ASSERT(desc->status & IRQ_DISABLED);
    ASSERT(spin_is_locked(&desc->lock));
    /* Can't route interrupts that don't exist */
    ASSERT(intc_hw_ops && desc->irq < intc_hw_ops->info->num_irqs);

    desc->handler = intc_hw_ops->host_irq_type;

    intc_set_irq_type(desc, desc->arch.type);
    intc_set_irq_priority(desc, priority);
}

int __init intc_make_domu_dt_node(const struct kernel_info *kinfo)
{
    if ( intc_hw_ops && intc_hw_ops->make_dom_dt_node )
        return intc_hw_ops->make_dom_dt_node(kinfo, intc_hw_ops->info->node);

    return -ENOSYS;
}

int map_device_irqs_to_domain(struct domain *d, struct dt_device_node *dev,
                              bool need_mapping,
                              struct rangeset *irq_ranges)
{
    return d->arch.vintc->ops->map_device_irqs_to_domain(d, dev, need_mapping,
                                                         irq_ranges);
}

int __init domain_vintc_init(struct domain *d)
{
    int ret = -EOPNOTSUPP;
    const enum intc_version ver = intc_hw_ops->info->hw_version;

    switch ( ver )
    {
    case INTC_APLIC:
        ret = domain_vaplic_init(d);
        break;

    default:
        printk("vintc (ver:%d) isn't implemented\n", ver);
        break;
    }

    if ( !ret )
        d->arch.vintc->info = intc_hw_ops->info;

    return ret;
}

void __init domain_vintc_deinit(struct domain *d)
{
    const enum intc_version ver = intc_hw_ops->info->hw_version;

    switch ( ver )
    {
    case INTC_APLIC:
        domain_vaplic_deinit(d);
        break;

    default:
        printk("vintc (ver:%d) isn't implemented\n", ver);
        break;
    }

}

void intc_state_save(struct vcpu *vcpu)
{
    enum intc_version hw_version = intc_hw_ops->info->hw_version;

    switch ( hw_version )
    {
    case INTC_APLIC:
        vaplic_state_save(vcpu);
        break;

    default:
        printk("%s: unsuuported interrupt controller: %d\n", __func__,
               hw_version);
    }
}

void intc_state_restore(struct vcpu *vcpu)
{
    enum intc_version hw_version = intc_hw_ops->info->hw_version;

    switch ( hw_version )
    {
    case INTC_APLIC:
        vaplic_state_restore(vcpu);
        break;

    default:
        printk("%s: unsuuported interrupt controller: %d\n", __func__,
               hw_version);
    }
}

/**
 * arch_move_irqs() - migrate the physical affinity of hardware mapped vIRQs
 * @v:  the vCPU, already assigned to the new pCPU
 *
 * arch_move_irqs() updates the physical affinity of all virtual IRQs
 * targetting this given vCPU. This only affects hardware mapped IRQs. The
 * new pCPU to target is already set in v->processor.
 * This is called by the core code after a vCPU has been migrated to a new
 * physical CPU.
 */
void arch_move_irqs(struct vcpu *v)
{
    struct vintc *vintc = v->domain->arch.vintc;

    if ( vintc->ops && vintc->ops->move_irqs )
        vintc->ops->move_irqs(v);
}
