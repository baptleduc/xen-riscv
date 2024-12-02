/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef ASM__RISCV__IRQ_H
#define ASM__RISCV__IRQ_H

#include <xen/bug.h>
#include <xen/device_tree.h>

#define NR_IRQS 1024

/*
 * TODO: Should IRQ_TYPE_* be moved to xen/irq.h and wrapped into
 * #ifdef CONFIG_HAS_DEVICE_TREE?
 */
/*
 * These defines correspond to the Xen internal representation of the
 * IRQ types. We choose to make them the same as the existing device
 * tree definitions for convenience.
 */
#define IRQ_TYPE_NONE           DT_IRQ_TYPE_NONE
#define IRQ_TYPE_EDGE_RISING    DT_IRQ_TYPE_EDGE_RISING
#define IRQ_TYPE_EDGE_FALLING   DT_IRQ_TYPE_EDGE_FALLING
#define IRQ_TYPE_EDGE_BOTH      DT_IRQ_TYPE_EDGE_BOTH
#define IRQ_TYPE_LEVEL_HIGH     DT_IRQ_TYPE_LEVEL_HIGH
#define IRQ_TYPE_LEVEL_LOW      DT_IRQ_TYPE_LEVEL_LOW
#define IRQ_TYPE_LEVEL_MASK     DT_IRQ_TYPE_LEVEL_MASK
#define IRQ_TYPE_SENSE_MASK     DT_IRQ_TYPE_SENSE_MASK
#define IRQ_TYPE_INVALID        DT_IRQ_TYPE_INVALID

#define IRQ_NO_PRIORITY 0

/* TODO */
#define nr_static_irqs 0
#define arch_hwdom_irqs(domid) 0U

#define domain_pirq_to_irq(d, pirq) (pirq)

#define arch_evtchn_bind_pirq(d, pirq) ((void)((d) + (pirq)))

struct arch_pirq {
};

struct arch_irq_desc {
    unsigned int type;
};

static inline void arch_move_irqs(struct vcpu *v)
{
    BUG_ON("unimplemented");
}

struct dt_device_node;
int platform_get_irq(const struct dt_device_node *device, int index);

void init_IRQ(void);

struct cpu_user_regs;
void do_IRQ(struct cpu_user_regs *regs, unsigned int irq);

struct irq_desc;
struct cpumask_t;
void irq_set_affinity(struct irq_desc *desc, const cpumask_t *cpu_mask);

#endif /* ASM__RISCV__IRQ_H */

/*
 * Local variables:
 * mode: C
 * c-file-style: "BSD"
 * c-basic-offset: 4
 * indent-tabs-mode: nil
 * End:
 */
