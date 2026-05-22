/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef RISCV_IRQ_H
#define RISCV_IRQ_H

#include <xen/bug.h>
#include <xen/device_tree.h>

#include <asm/irq-dt.h>

/*
 * According to the AIA spec:
 *   The maximum number of interrupt sources an APLIC may support is 1023.
 *
 * The same is true for PLIC.
 *
 * Interrupt Source 0 is reserved and shall never generate an interrupt.
 */
#define NR_IRQS 1024

#define IRQ_NO_PRIORITY 0

/* TODO */
#define nr_irqs 0U
#define nr_static_irqs 0
#define arch_hwdom_irqs(domid) 0U

#define domain_pirq_to_irq(d, pirq) (pirq)

#define arch_evtchn_bind_pirq(d, pirq) ((void)((d) + (pirq)))

struct arch_pirq {
};

struct arch_irq_desc {
    unsigned int type;
};

struct irq_desc *irq_to_desc(unsigned int irq);
#define irq_to_desc irq_to_desc

struct cpu_user_regs;
struct domain;
struct dt_device_node;

/* Describe an IRQ assigned to a guest */
struct irq_guest
{
    struct domain *d;
    unsigned int virq;
    /*
     * The action of a guest IRQ has the same lifetime as this structure, so
     * embed it here to have both covered by a single allocation. Consequently
     * it must not be freed on its own, which is why free_on_release is left
     * false for it (see irq_release_action()).
     */
    struct irqaction action;
};

/*
 * Nothing to do: the vINTC state of a vCPU moved to another pCPU is updated
 * by the vCPU itself on its way back to the guest, see vintc_enter_guest().
 */
static inline void arch_move_irqs(struct vcpu *v)
{
}

int platform_get_irq(const struct dt_device_node *device, int index);

void init_IRQ(void);

void do_IRQ(struct cpu_user_regs *regs, unsigned int irq);

int route_irq_to_guest(struct domain *d, unsigned int virq,
                       unsigned int irq, const char *devname);

int release_guest_irq(const struct domain *d, unsigned int virq);

#endif /* RISCV_IRQ_H */

/*
 * Local variables:
 * mode: C
 * c-file-style: "BSD"
 * c-basic-offset: 4
 * indent-tabs-mode: nil
 * End:
 */
