/* SPDX-License-Identifier: MIT */

/*
 * (c) 2023-2024 Microchip Technology Inc.
 * (c) 2024 Vates
 */

#ifndef ASM__RISCV__INTERRUPT_CONTOLLER_H
#define ASM__RISCV__INTERRUPT_CONTOLLER_H

enum intc_version {
    INTC_APLIC,
};

struct intc_info {
    enum intc_version hw_version;
    const struct dt_device_node *node;

    /* number of irqs */
    unsigned int nr_irqs;
};

struct intc_hw_operations {
    /* Hold intc hw information */
    const struct intc_info *info;
    /* Initialize the intc and the boot CPU */
    int (*init)(void);

    /* hw_irq_controller to enable/disable/eoi host irq */
    hw_irq_controller *host_irq_type;

    /* Set IRQ type */
    void (*set_irq_type)(struct irq_desc *desc, unsigned int type);
    /* Set IRQ priority */
    void (*set_irq_priority)(struct irq_desc *desc, unsigned int priority);

    /* handle external interrupt */
    void (*handle_interrupt)(unsigned long cause, struct cpu_user_regs *regs);
};

struct vintc {
    const struct intc_info *info;
    int (*emulate_load)(struct vcpu *vcpu, unsigned long addr, uint32_t *out);
    int (*emulate_store)(struct vcpu *vcpu, unsigned long addr, uint32_t in);
    int (*is_access)(struct vcpu *vcpu, unsigned long addr);
};

void intc_preinit(void);

void intc_init(void);

void register_intc_ops(const struct intc_hw_operations *ops);

struct irq_desc;
void intc_route_irq_to_xen(struct irq_desc *desc, unsigned int priority);

struct cpu_user_regs;
void intc_handle_external_irqs(unsigned long cause, struct cpu_user_regs *regs);

struct  vcpu;
struct vintc * intc_alloc_vintc(struct vcpu *v);
void intc_free_vintc(struct vintc *virt_intc);

#endif /* ASM__RISCV__INTERRUPT_CONTOLLER_H */
