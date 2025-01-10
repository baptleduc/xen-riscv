/* SPDX-License-Identifier: GPL-2.0-only */

#include <xen/acpi.h>
#include <xen/bug.h>
#include <xen/device_tree.h>
#include <xen/init.h>
#include <xen/irq.h>
#include <xen/lib.h>
#include <xen/spinlock.h>

#include <asm/intc.h>
#include <asm/vaplic.h>

static const struct intc_hw_operations *intc_hw_ops;

void register_intc_ops(const struct intc_hw_operations *ops)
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
    ASSERT(intc_hw_ops);

    if ( intc_hw_ops->init() )
        panic("Failed to initialize the interrupt controller drivers\n");
}

/* desc->irq needs to be disabled before calling this function */
static void intc_set_irq_type(struct irq_desc *desc, unsigned int type)
{
    ASSERT(test_bit(_IRQ_DISABLED, &desc->status));
    ASSERT(spin_is_locked(&desc->lock));
    ASSERT(type != IRQ_TYPE_INVALID);
    ASSERT(intc_hw_ops && intc_hw_ops->set_irq_type);

    intc_hw_ops->set_irq_type(desc, type);
}

static void intc_set_irq_priority(struct irq_desc *desc, unsigned int priority)
{
    ASSERT(intc_hw_ops && intc_hw_ops->set_irq_priority);

    intc_hw_ops->set_irq_priority(desc, priority);
}

void intc_handle_external_irqs(unsigned long cause, struct cpu_user_regs *regs)
{
    ASSERT(intc_hw_ops && intc_hw_ops->handle_interrupt);

    intc_hw_ops->handle_interrupt(cause, regs);
}

void intc_route_irq_to_xen(struct irq_desc *desc, unsigned int priority)
{
    ASSERT(test_bit(_IRQ_DISABLED, &desc->status));
    ASSERT(spin_is_locked(&desc->lock));
    /* Can't route interrupts that don't exist */
    ASSERT(intc_hw_ops && desc->irq < intc_hw_ops->info->nr_irqs);

    desc->handler = intc_hw_ops->host_irq_type;

    intc_set_irq_type(desc, desc->arch.type);
    intc_set_irq_priority(desc, priority);
}

struct vintc * intc_alloc_vintc(struct vcpu *vcpu)
{
    struct vintc *v;

    switch ( intc_hw_ops->info->hw_version )
    {
    case INTC_APLIC:
        v = &vaplic_alloc(vcpu)->base;
        break;
    default:
        printk(XENLOG_WARNING "need to add allocation vgic?\n");
        return NULL;
    }

    if ( v )
        v->info = intc_hw_ops->info;

    /* phandle will be updated during the dom0/domU creation */
    return v;
}

void intc_free_vintc(struct vintc *virt_intc)
{
    if ( !virt_intc )
        return;

    panic("%s: Unsupported interrupt controller operation\n", __func__);
}
