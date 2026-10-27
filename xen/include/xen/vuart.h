/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * UART emulator framework.
 *
 */

#ifndef XEN_VUART_H
#define XEN_VUART_H

#include <xen/serial.h>
#include <public/xen.h>

struct kernel_info;
struct vuart_emulator;

enum {
    VUART_CONSOLE_INPUT = BIT(0, U), /* Physical console input forwarding. */
};

/*
 * FIXME: #ifdef is temporary to avoid clash with
 *   arch/arm/include/asm/domain.h
 */
#ifdef CONFIG_VUART_FRAMEWORK
struct vuart {
    const struct vuart_emulator *emulator;
    struct vuart_info *info;
    struct domain *owner;
    void *vdev;
};
#endif

struct vuart_emulator {
    /* UART compatible string. Cannot be NULL or empty. */
    const char *compatible;

    /*
     * Allocate emulated UART state (RX/TX FIFOs, locks, initialize registers,
     * hook I/O handlers, etc.)
     * Cannot be NULL.
     */
    void *(*alloc)(struct domain *d, const struct vuart_info *info);

    /*
     * Release resources used to emulate UART state (flush RX/TX FIFOs, unhook
     * I/O handlers, etc.).
     * Cannot be NULL.
     */
    void (*free)(void *arg);

    /*
     * Print emulated UART state (e.g. emulated registers) on the diagnostic
     * console.
     * Can be NULL.
     */
    void (*dump_state)(void *arg);

    /*
     * Place character to the emulated RX FIFO.
     * Used to forward physical console input to the guest OS.
     * Can be NULL.
     */
    int (*put_rx)(void *arg, char c);

    /*
     * Add the node describing the emulated UART to the device tree of the
     * domain being constructed.
     * Can be NULL.
     */
    int (*add_node)(void *arg, struct kernel_info *kinfo);
};

#define VUART_REGISTER(name, x) \
    static const struct vuart_emulator name##_entry \
        __used_section(".data.rel.ro.vuart") = x

struct vuart *vuart_find_by_io_range(struct domain *d,
                                     unsigned long base_addr,
                                     unsigned long size);

int vuart_put_rx(struct domain *d, char c);

const struct vuart_info *vuart_probe(const struct domain *d);

#ifdef CONFIG_VUART_FRAMEWORK

int vuart_init(struct domain *d, const struct vuart_info *info);
void vuart_deinit(struct domain *d);
void vuart_dump_state(const struct domain *d);
bool domain_has_vuart(const struct domain *d);
int vuart_add_node(const struct domain *d, struct kernel_info *kinfo);

#else

static inline int vuart_init(struct domain *d, const struct vuart_info *info)
{
    return 0;
}

static inline void vuart_deinit(struct domain *d)
{
}

static inline void vuart_dump_state(const struct domain *d)
{
}

static inline bool domain_has_vuart(const struct domain *d)
{
    return false;
}

static inline int vuart_add_node(const struct domain *d,
                                 struct kernel_info *kinfo)
{
    return 0;
}

#endif /* CONFIG_VUART_FRAMEWORK */

#endif /* XEN_VUART_H */

/*
 * Local variables:
 * mode: C
 * c-file-style: "BSD"
 * c-basic-offset: 4
 * indent-tabs-mode: nil
 * End:
 */

