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

struct cpu_user_regs;
struct domain;
struct dt_device_node;
struct irq_desc;
struct kernel_info;
struct rangeset;
struct vcpu;

struct intc_info {
    enum intc_version hw_version;
    const struct dt_device_node *node;

    /* number of irqs */
    unsigned int num_irqs;

    /* private data pointer of the interrupt controller */
    void *private;
};

struct intc_hw_operations {
    /* Hold intc hw information */
    const struct intc_info *info;
    /* Initialize the intc and the boot CPU */
    int (*init)(void);

    /* hw_irq_controller to enable/disable/eoi host irq */
    const struct hw_interrupt_type *host_irq_type;

    /* Set IRQ type */
    void (*set_irq_type)(struct irq_desc *desc, unsigned int type);
    /* Set IRQ priority */
    void (*set_irq_priority)(struct irq_desc *desc, unsigned int priority);

    /* handle external interrupt */
    void (*handle_interrupt)(struct cpu_user_regs *regs);

    /* Create interrupt controller node for domain */
    int (*make_dom_dt_node)(const struct kernel_info *kinfo,
                            const struct dt_device_node *intc);
};

struct vintc_ops {
    /* Initialize some vINTC-related stuff for a vCPU */
    int (*vcpu_init)(struct vcpu *vcpu);

    /* Emulate load to virtual interrupt controller MMIOs */
    int (*emulate_load)(const struct vcpu *vcpu, unsigned long addr,
                        uint32_t *out);

    /* Emulate store to virtual interrupt controller MMIOs */
    int (*emulate_store)(const struct vcpu *vcpu, unsigned long addr,
                         uint32_t in);

    /* Check if a register is virtual interrupt controller MMIO */
    int (*is_access)(const struct vcpu *vcpu, const unsigned long addr);

    /*
     * Retrieves the interrupts configuration from a device tree node and maps
     * those interrupts to the target domain.
     */
    int (*map_device_irqs_to_domain)(struct domain *d,
                                     struct dt_device_node *dev,
                                     bool need_mapping,
                                     struct rangeset *irq_ranges);

    void (*move_irqs)(struct vcpu *v);
};

struct vintc {
    const struct intc_info *info;
    const struct vintc_ops *ops;

    void *private;
};

void intc_preinit(void);

void register_intc_ops(const struct intc_hw_operations *ops);

void intc_init(void);

void intc_route_irq_to_xen(struct irq_desc *desc, unsigned int priority);

void intc_handle_external_irqs(struct cpu_user_regs *regs);

int intc_make_domu_dt_node(const struct kernel_info *kinfo);

int domain_vintc_init(struct domain *d);
void domain_vintc_deinit(struct domain *d);

void intc_state_save(struct vcpu *vcpu);
void intc_state_restore(struct vcpu *vcpu);

#endif /* ASM__RISCV__INTERRUPT_CONTOLLER_H */
