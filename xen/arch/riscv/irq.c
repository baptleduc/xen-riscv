/* SPDX-License-Identifier: GPL-2.0-or-later */

/*
 * RISC-V Trap handlers
 *
 * Copyright (c) 2024 Vates
 */

#include <xen/bitops.h>
#include <xen/bug.h>
#include <xen/cpumask.h>
#include <xen/device_tree.h>
#include <xen/errno.h>
#include <xen/init.h>
#include <xen/irq.h>
#include <xen/spinlock.h>

#include <asm/hardirq.h>
#include <asm/intc.h>

static irq_desc_t irq_desc[NR_IRQS];

static bool irq_validate_new_type(unsigned int curr, unsigned int new)
{
    return (curr == IRQ_TYPE_INVALID || curr == new );
}

static int irq_set_type(unsigned int irq, unsigned int type)
{
    unsigned long flags;
    struct irq_desc *desc = irq_to_desc(irq);
    int ret = -EBUSY;

    spin_lock_irqsave(&desc->lock, flags);

    if ( !irq_validate_new_type(desc->arch.type, type) )
        goto err;

    desc->arch.type = type;

    ret = 0;

err:
    spin_unlock_irqrestore(&desc->lock, flags);

    return ret;
}

int platform_get_irq(const struct dt_device_node *device, int index)
{
    struct dt_irq dt_irq;

    if ( dt_device_get_irq(device, index, &dt_irq) )
        return -1;

    if ( irq_set_type(dt_irq.irq, dt_irq.type) )
        return -1;

    return dt_irq.irq;
}

static int __setup_irq(struct irq_desc *desc, unsigned int irqflags,
                       struct irqaction *new)
{
    bool shared = irqflags & IRQF_SHARED;

    ASSERT(new != NULL);

    /* Sanity checks:
     *  - if the IRQ is marked as shared
     *  - dev_id is not NULL when IRQF_SHARED is set
     */
    if ( desc->action != NULL && (!test_bit(_IRQF_SHARED, &desc->status)
         || !shared) )
        return -EINVAL;
    if ( shared && new->dev_id == NULL )
        return -EINVAL;

    if ( shared )
        set_bit(_IRQF_SHARED, &desc->status);

#ifdef CONFIG_IRQ_HAS_MULTIPLE_ACTION
    new->next = desc->action;
    smp_mb();
#endif

    desc->action = new;
    smp_mb();

    return 0;
}

void irq_set_affinity(struct irq_desc *desc, const cpumask_t *cpu_mask)
{
    if ( desc != NULL )
        desc->handler->set_affinity(desc, cpu_mask);
}

int setup_irq(unsigned int irq, unsigned int irqflags, struct irqaction *new)
{
    int rc;
    unsigned long flags;
    struct irq_desc *desc;
    bool disabled;

    desc = irq_to_desc(irq);

    spin_lock_irqsave(&desc->lock, flags);

    disabled = (desc->action == NULL);

    if ( test_bit(_IRQ_GUEST, &desc->status) )
    {
        spin_unlock_irqrestore(&desc->lock, flags);
        /*
         * TODO: would be nice to have functionality to print which domain owns
         *       an IRQ.
         */
        printk(XENLOG_ERR "ERROR: IRQ %u is already in use by a domain\n", irq);
        return -EBUSY;
    }

    rc = __setup_irq(desc, irqflags, new);
    if ( rc )
        goto err;

    /* First time the IRQ is setup */
    if ( disabled )
    {
        /* disable irq by default */
        set_bit(_IRQ_DISABLED, &desc->status);

        /* route interrupt to xen */
        intc_route_irq_to_xen(desc, IRQ_NO_PRIORITY);

        /*
         * we don't care for now which CPU will receive the
         * interrupt
         *
         * TODO: Handle case where IRQ is setup on different CPU than
         * the targeted CPU and the priority.
         */
        irq_set_affinity(desc, cpumask_of(smp_processor_id()));
        desc->handler->startup(desc);
        /* enable irq */
        clear_bit(_IRQ_DISABLED, &desc->status);
    }

err:
    spin_unlock_irqrestore(&desc->lock, flags);

    return rc;
}

int arch_init_one_irq_desc(struct irq_desc *desc)
{
    desc->arch.type = IRQ_TYPE_INVALID;
    return 0;
}

static int __init init_irq_data(void)
{
    int irq;

    for ( irq = 0; irq < NR_IRQS; irq++ )
    {
        struct irq_desc *desc = irq_to_desc(irq);
        int rc = init_one_irq_desc(desc);

        if ( rc )
            return rc;

        desc->irq = irq;
        desc->action  = NULL;
    }

    return 0;
}

void __init init_IRQ(void)
{
    if ( init_irq_data() < 0 )
        panic("initialization of IRQ data failed\n");
}

/* Dispatch an interrupt */
void do_IRQ(struct cpu_user_regs *regs, unsigned int irq)
{
    struct irq_desc *desc = irq_to_desc(irq);
    struct irqaction *action;

    irq_enter();

    spin_lock(&desc->lock);
    desc->handler->ack(desc);

    if ( test_bit(_IRQ_DISABLED, &desc->status) )
        goto out;

    set_bit(_IRQ_INPROGRESS, &desc->status);

    action = desc->action;

    spin_unlock_irq(&desc->lock);

#ifndef CONFIG_IRQ_HAS_MULTIPLE_ACTION
    action->handler(irq, action->dev_id);
#else
    do {
        action->handler(irq, action->dev_id);
        action = action->next;
    } while ( action );
#endif /* CONFIG_IRQ_HAS_MULTIPLE_ACTION */

    spin_lock_irq(&desc->lock);

    clear_bit(_IRQ_INPROGRESS, &desc->status);

out:
    desc->handler->end(desc);
    spin_unlock(&desc->lock);
    irq_exit();
}
