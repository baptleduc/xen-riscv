/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * NS16550-compatible UART Emulator.
 *
 * See:
 * - Serial and UART Tutorial:
 *     https://download.freebsd.org/doc/en/articles/serial-uart/serial-uart_en.pdf
 * - UART w/ 16 byte FIFO:
 *     https://www.ti.com/lit/ds/symlink/tl16c550c.pdf
 * - UART w/ 64 byte FIFO:
 *     https://www.ti.com/lit/ds/symlink/tl16c750.pdf
 * - DesignWare DW_apb_uart Databook, v4.02a:
 *     https://iccircle.com/static/upload/img20240313113905.pdf
 *
 * Limitations:
 * - Only x86 (I/O port based UART) and RISC-V (MMIO based UART);
 * - Only Xen console as a backend, no inter-domain communication (similar to
 *   vpl011 on Arm);
 * - Only 8n1 emulation (8-bit data, no parity, 1 stop bit);
 * - No baud rate emulation (reports 115200 baud to the guest OS);
 * - No FIFO-less mode emulation;
 * - No RX FIFO interrupt moderation (FCR) emulation;
 * - No integration w/ VM snapshotting (HVM_REGISTER_SAVE_RESTORE() and
 *   friends);
 * - No ISA IRQ sharing allowed;
 * - No MMIO-based UART emulation on x86.
 */

#define pr_prefix               "ns16x50"
#define pr_fmt(fmt)             pr_prefix ": " fmt

#ifdef CONFIG_VUART_NS16X50_DEBUG
#define guest_prefix            "FROM GUEST "
#define ns16x50_log_level       2
#else
#define guest_prefix            ""
#define ns16x50_log_level       0
#endif

#ifdef CONFIG_X86
#include <asm/x86_emulate.h>
#else
#include <asm/intc.h>
#include <asm/mmio.h>
#endif

#include <xen/8250-uart.h>
#include <xen/console.h>
#include <xen/err.h>
#ifdef CONFIG_DOM0LESS_BOOT
#include <xen/fdt-domain-build.h>
#include <xen/libfdt/libfdt.h>
#endif
#include <xen/iocap.h>
#include <xen/vuart.h>
#include <xen/xvmalloc.h>

#include <public/hvm/ioreq.h>
#include <public/io/console.h>

#define ns16x50_log(n, lvl, vdev, fmt, args...) \
do { \
    if ( ns16x50_log_level >= n ) \
        gprintk(lvl, pr_fmt("%s: " fmt), (vdev)->name, ## args); \
} while (0)

#define ns16x50_err(vdev, fmt, args...) \
    ns16x50_log(0, XENLOG_ERR, vdev, fmt, ## args)
#define ns16x50_warn(vdev, fmt, args...) \
    ns16x50_log(1, XENLOG_WARNING, vdev, fmt, ## args)
#define ns16x50_info(vdev, fmt, args...) \
    ns16x50_log(2, XENLOG_INFO, vdev, fmt, ## args)
#define ns16x50_debug(vdev, fmt, args...) \
    ns16x50_log(3, XENLOG_DEBUG, vdev, fmt, ## args)

/*
 * Helper register definitions.
 */
#define UART_LSR_MASK           (UART_LSR_OE | UART_LSR_BI)

#define UART_MCR_MASK           (UART_MCR_DTR | UART_MCR_RTS | \
                                 UART_MCR_OUT1 | UART_MCR_OUT2 | \
                                 UART_MCR_LOOP)

/*
 * Number of supported registers in the UART.
 */
#define NS16X50_REGS_NUM        (UART_SCR + 1)

/*
 * Number of emulated registers.
 *
 * - Emulated registers [0..NS16X50_REGS_NUM] are R/W registers for DLAB=0.
 * - DLAB=1, R/W, DLL         = (NS16X50_REGS_NUM + 0)
 * - DLAB=1, R/W, DLM         = (NS16X50_REGS_NUM + 1)
 */
#define NS16X50_EMU_REGS_NUM    (NS16X50_REGS_NUM + 2)

/*
 * Virtual ns16x50 device state.
 */
struct vuart_ns16x50 {
    uint8_t regs[NS16X50_EMU_REGS_NUM]; /* Emulated registers */
    const struct vuart_info *info;      /* UART description */
    struct domain *owner;               /* Owner domain */
    const char *name;                   /* Device name */
    spinlock_t lock;                    /* Protection */
    struct xencons_interface cons;      /* Emulated RX/TX FIFOs */
    bool irq_asserted;                  /* IRQ line status */
    bool thr_pending;                   /* THR interrupt reason status */
};

/*
 * On x86 the I/O port handler runs with IRQs enabled, and asserts the IRQ under
 * vdev->lock through vPIC or vIOAPIC, the locks of which aren't IRQ-safe. On
 * RISC-V the MMIO handlers run with IRQs disabled, and the console input comes
 * with IRQs enabled, so vdev->lock has to be taken with IRQs disabled
 * everywhere.
 */
static inline void ns16x50_lock(struct vuart_ns16x50 *vdev,
                                unsigned long *flags)
{
#ifdef CONFIG_X86
    spin_lock(&vdev->lock);
#else
    spin_lock_irqsave(&vdev->lock, *flags);
#endif
}

static inline bool ns16x50_trylock(struct vuart_ns16x50 *vdev,
                                   unsigned long *flags)
{
#ifdef CONFIG_X86
    return spin_trylock(&vdev->lock);
#else
    return spin_trylock_irqsave(&vdev->lock, *flags);
#endif
}

static inline void ns16x50_unlock(struct vuart_ns16x50 *vdev,
                                  unsigned long *flags)
{
#ifdef CONFIG_X86
    spin_unlock(&vdev->lock);
#else
    spin_unlock_irqrestore(&vdev->lock, *flags);
#endif
}

static bool ns16x50_fifo_rx_empty(const struct vuart_ns16x50 *vdev)
{
    const struct xencons_interface *cons = &vdev->cons;

    return cons->in_prod == cons->in_cons;
}

static bool ns16x50_fifo_rx_full(const struct vuart_ns16x50 *vdev)
{
    const struct xencons_interface *cons = &vdev->cons;

    return cons->in_prod - cons->in_cons == ARRAY_SIZE(cons->in);
}

static void ns16x50_fifo_rx_reset(struct vuart_ns16x50 *vdev)
{
    struct xencons_interface *cons = &vdev->cons;

    cons->in_cons = cons->in_prod;
}

/*
 * Transfer character from RX FIFO and return the RX FIFO status after the
 * transfer.
 */
static int ns16x50_fifo_rx_getchar(struct vuart_ns16x50 *vdev, uint8_t *ptr)
{
    struct xencons_interface *cons = &vdev->cons;

    if ( ns16x50_fifo_rx_empty(vdev) )
        return -ENODATA;

    *ptr = cons->in[MASK_XENCONS_IDX(cons->in_cons, cons->in)];
    cons->in_cons++;

    return ns16x50_fifo_rx_empty(vdev) ? -ENODATA : 0;
}

static int ns16x50_fifo_rx_putchar(struct vuart_ns16x50 *vdev, char c)
{
    struct xencons_interface *cons = &vdev->cons;
    int rc;

    /*
     * FIFO-less 8250/16450 UARTs: newly arrived word overwrites the contents
     * of the THR.
     */
    if ( ns16x50_fifo_rx_full(vdev) )
    {
        ns16x50_debug(vdev, "RX FIFO full; resetting\n");
        ns16x50_fifo_rx_reset(vdev);
        rc = -ENOSPC;
    }
    else
        rc = 0;

    cons->in[MASK_XENCONS_IDX(cons->in_prod, cons->in)] = c;
    cons->in_prod++;

    return rc;
}

static bool ns16x50_fifo_tx_full(const struct vuart_ns16x50 *vdev)
{
    const struct xencons_interface *cons = &vdev->cons;

    return cons->out_prod - cons->out_cons == ARRAY_SIZE(cons->out);
}

static void ns16x50_fifo_tx_reset(struct vuart_ns16x50 *vdev)
{
    struct xencons_interface *cons = &vdev->cons;

    cons->out_cons = cons->out_prod;
}

/*
 * Flush cached output to Xen console.
 */
static void ns16x50_fifo_tx_flush(struct vuart_ns16x50 *vdev)
{
    struct xencons_interface *cons = &vdev->cons;
    struct domain *d = vdev->owner;
    XENCONS_RING_IDX i, j, n, m, len = cons->out_prod - cons->out_cons;

    ASSERT(len <= ARRAY_SIZE(cons->out));
    if ( !len )
        return;

    /* Tail of the FIFO */
    i = MASK_XENCONS_IDX(cons->out_cons, cons->out);
    n = min_t(XENCONS_RING_IDX, len, ARRAY_SIZE(cons->out) - i);

    /* Head of the FIFO */
    j = 0;
    m = len - n;

    /* Linearize the FIFO */
    if ( m )
        guest_printk(d, guest_prefix "%.*s%.*s",
                     n, &cons->out[i],
                     m, &cons->out[j]);
    else
        guest_printk(d, guest_prefix "%.*s", n, &cons->out[i]);

    cons->out_cons += len;
}

/*
 * Accumulate guest OS output before sending to Xen console.
 */
static void ns16x50_fifo_tx_putchar(struct vuart_ns16x50 *vdev, char ch)
{
    struct xencons_interface *cons = &vdev->cons;

    if ( !is_console_printable(ch) )
        return;

    if ( !ns16x50_fifo_tx_full(vdev) )
    {
        cons->out[MASK_XENCONS_IDX(cons->out_prod, cons->out)] = ch;
        cons->out_prod++;
    }

    if ( ch == '\n' || ch == '\0' || ns16x50_fifo_tx_full(vdev) )
        ns16x50_fifo_tx_flush(vdev);
}

static bool ns16x50_is_tranceiver_enabled(const struct vuart_ns16x50 *vdev)
{
    BUG_ON(vdev->regs[UART_LCR] & UART_LCR_DLAB);

    /* DLL set to 0 disables serial communication. */
    return vdev->regs[NS16X50_REGS_NUM + UART_DLL];
}

static bool cf_check ns16x50_iir_check_lsi(const struct vuart_ns16x50 *vdev)
{
    return vdev->regs[UART_LSR] & UART_LSR_MASK;
}

static bool cf_check ns16x50_iir_check_rda(const struct vuart_ns16x50 *vdev)
{
    return !ns16x50_fifo_rx_empty(vdev);
}

static bool cf_check ns16x50_iir_check_thr(const struct vuart_ns16x50 *vdev)
{
    return vdev->thr_pending;
}

static bool cf_check ns16x50_iir_check_msi(const struct vuart_ns16x50 *vdev)
{
    return vdev->regs[UART_MSR] & UART_MSR_CHANGE;
}

/*
 * Get the interrupt identity reason.
 *
 * IIR is re-calculated once called, because ns16x50 always reports high
 * priority events first.
 */
static uint8_t ns16x50_iir_get(const struct vuart_ns16x50 *vdev)
{
    /*
     * Interrupt identity reasons by priority.
     * NB: high priority are at lower indexes below.
     */
    static const struct {
        bool (*check)(const struct vuart_ns16x50 *vdev);
        uint8_t ier;
        uint8_t iir;
    } iir_by_prio[] = {
        [0] = { ns16x50_iir_check_lsi, UART_IER_ELSI,   UART_IIR_LSI },
        [1] = { ns16x50_iir_check_rda, UART_IER_ERDAI,  UART_IIR_RDA },
        [2] = { ns16x50_iir_check_thr, UART_IER_ETHREI, UART_IIR_THR },
        [3] = { ns16x50_iir_check_msi, UART_IER_EMSI,   UART_IIR_MSI },
    };
    const uint8_t *regs = vdev->regs;
    uint8_t iir = 0;
    unsigned int i;

    for ( i = 0; i < ARRAY_SIZE(iir_by_prio); i++ )
    {
        if ( (regs[UART_IER] & iir_by_prio[i].ier) &&
             iir_by_prio[i].check(vdev) )
            break;

    }
    if ( i == ARRAY_SIZE(iir_by_prio) )
        iir |= UART_IIR_NOINT;
    else
        iir |= iir_by_prio[i].iir;

    if ( regs[UART_FCR] & UART_FCR_ENABLE )
        iir |= UART_IIR_FE;

    return iir;
}

/*
 * Assert/deassert virtual ns16x50 interrupt line.
 */
static void ns16x50_irq_check(struct vuart_ns16x50 *vdev)
{
    const struct vuart_info *info = vdev->info;
    struct domain *d = vdev->owner;
    uint8_t iir = ns16x50_iir_get(vdev);
    bool asserted = !(iir & UART_IIR_NOINT);

    /*
     * On a PC-compatible UART OUT2 gates the ISA interrupt.
     * Linux'es autoconfig_irq() expects when it toggles MCR.OUT2 during IRQ
     * probing.
     */
    asserted &= !!(vdev->regs[UART_MCR] & UART_MCR_OUT2);

    if ( asserted == vdev->irq_asserted )
        return;

    vdev->irq_asserted = asserted;

#ifdef CONFIG_X86
    if ( has_vpic(d) )
    {
        if ( asserted )
            hvm_isa_irq_assert(d, info->irq, vioapic_get_vector);
        else
            hvm_isa_irq_deassert(d, info->irq);
    }
    else if ( has_vioapic(d) )
    {
        /*
         * Inject the positive edge only on a low -> high transition.
         */
        if ( asserted )
            hvm_ioapic_assert(d, info->irq, false);
    }
    else
        ASSERT_UNREACHABLE();

    ns16x50_debug(vdev, "IRQ#%d IIR 0x%02x %s via %s\n",
                  info->irq,
                  iir,
                  asserted ? "assert" : "deassert",
                  has_vpic(d) ? "vPIC" : "vIOAPIC");
#else
    /* The line drives a virtual source of the vINTC, as a level. */
    vintc_set_irq_level(d, info->irq, asserted);

    ns16x50_debug(vdev, "IRQ#%d IIR 0x%02x %s\n",
                  info->irq,
                  iir,
                  asserted ? "assert" : "deassert");
#endif
}

/*
 * Emulate 8-bit write access to ns16x50 register.
 */
static int ns16x50_io_write8(
    struct vuart_ns16x50 *vdev, uint32_t reg, uint8_t *data)
{
    uint8_t *regs = vdev->regs;
    uint8_t val = *data;
    int rc = 0;

    switch ( reg )
    {
    case UART_THR: /* DLAB=0 --> UART_RBR, DLAB=1 --> UART_DLL */
        /* DLAB=1 */
        if ( regs[UART_LCR] & UART_LCR_DLAB )
        {
            regs[NS16X50_REGS_NUM + UART_DLL] = val;
            break;
        }

        /* DLAB=0 */
        if ( !ns16x50_is_tranceiver_enabled(vdev) )
            break;

        /*
         * THR is no longer empty.
         */
        vdev->thr_pending = false;
        regs[UART_LSR] &= ~(UART_LSR_THRE | UART_LSR_TEMT);

        /*
         * Drop the IRQ line before completing this immediate
         * transmission, if THRE was its only reason.
         */
        ns16x50_irq_check(vdev);

        if ( regs[UART_MCR] & UART_MCR_LOOP )
        {
            if ( ns16x50_fifo_rx_putchar(vdev, val) )
                regs[UART_LSR] |= UART_LSR_OE;

            regs[UART_LSR] |= UART_LSR_DR;
        }
        else
            ns16x50_fifo_tx_putchar(vdev, val);

        /*
         * Backend transmission is synchronous in this emulator,
         * so THR is immediately empty again.
         */
        regs[UART_LSR] |= UART_LSR_THRE | UART_LSR_TEMT;
        vdev->thr_pending = true;

        break;

    case UART_IER: /* DLAB=0 --> UART_IER, DLAB=1 --> UART_DLM */
        /* DLAB=1 */
        if ( regs[UART_LCR] & UART_LCR_DLAB )
        {
            regs[NS16X50_REGS_NUM + UART_DLM] = val;
        }
        /* DLAB=0 */
        else
        {
            uint8_t old = regs[UART_IER];

            regs[UART_IER] = val & UART_IER_ALL_INTR;

            if ( (old ^ regs[UART_IER]) & UART_IER_ETHREI )
                vdev->thr_pending = ( (regs[UART_IER] & UART_IER_ETHREI) &&
                                       (regs[UART_LSR] & UART_LSR_THRE) );
        }
        break;

    case UART_FCR: /* WO */
        if ( val & UART_FCR_RSRVD0 )
            ns16x50_warn(vdev, "FCR: attempt to set reserved bit: %x\n",
                         UART_FCR_RSRVD0);

        if ( val & UART_FCR_RSRVD1 )
            ns16x50_warn(vdev, "FCR: attempt to set reserved bit: %x\n",
                         UART_FCR_RSRVD1);

        if ( val & UART_FCR_CLRX )
        {
            ns16x50_fifo_rx_reset(vdev);
            regs[UART_LSR] &= ~UART_LSR_DR;
        }

        if ( val & UART_FCR_CLTX )
        {
            ns16x50_fifo_tx_reset(vdev);

            regs[UART_LSR] |= UART_LSR_THRE | UART_LSR_TEMT;
            vdev->thr_pending = true;
        }

        if ( val & UART_FCR_ENABLE )
            val &= UART_FCR_ENABLE | UART_FCR_DMA |
                   UART_FCR_RTB0 | UART_FCR_RTB1;
        else
            val = 0;

        regs[UART_FCR] = val;

        break;

    case UART_LCR:
        regs[UART_LCR] = val;
        break;

    case UART_MCR: {
        uint8_t msr_curr, msr_next, msr_delta;

        msr_curr = regs[UART_MSR];
        msr_next = 0;
        msr_delta = 0;

        if ( val & UART_MCR_RSRVD0 )
            ns16x50_warn(vdev, "MCR: attempt to set reserved bit: %x\n",
                         UART_MCR_RSRVD0);

        if ( val & UART_MCR_TCRTLR )
            ns16x50_warn(vdev, "MCR: not supported: %x\n",
                         UART_MCR_TCRTLR);

        if ( val & UART_MCR_RSRVD1 )
            ns16x50_warn(vdev, "MCR: attempt to set reserved bit: %x\n",
                         UART_MCR_RSRVD1);

        /* Set modem status */
        if ( val & UART_MCR_LOOP )
        {
            if ( val & UART_MCR_DTR )
                msr_next |= UART_MSR_DSR;
            if ( val & UART_MCR_RTS )
                msr_next |= UART_MSR_CTS;
            if ( val & UART_MCR_OUT1 )
                msr_next |= UART_MSR_RI;
            if ( val & UART_MCR_OUT2 )
                msr_next |= UART_MSR_DCD;
        }
        else
            msr_next |= UART_MSR_DCD | UART_MSR_DSR | UART_MSR_CTS;

        /* Calculate changes in modem status */
        if ( (msr_curr & UART_MSR_CTS) ^ (msr_next & UART_MSR_CTS) )
            msr_delta |= UART_MSR_DCTS;
        if ( (msr_curr & UART_MSR_DSR) ^ (msr_next & UART_MSR_DSR) )
            msr_delta |= UART_MSR_DDSR;
        if ( !(msr_curr & UART_MSR_RI) && (msr_next & UART_MSR_RI) )
            msr_delta |= UART_MSR_TERI;
        if ( (msr_curr & UART_MSR_DCD) ^ (msr_next & UART_MSR_DCD) )
            msr_delta |= UART_MSR_DDCD;

        regs[UART_MCR] = val & UART_MCR_MASK;
        regs[UART_MSR] = msr_next | msr_delta;

        break;
    }

    /* NB: Firmware (e.g. OVMF) may rely on SCR presence. */
    case UART_SCR:
        regs[UART_SCR] = val;
        break;

    case UART_LSR: /* RO */
    case UART_MSR: /* RO */
    default:
        rc = -EINVAL;
        break;
    }

    ns16x50_irq_check(vdev);

    return rc;
}

/*
 * Emulate 16-bit write access to ns16x50 register.
 * NB: some guest OSes use outw() to access UART_DLL.
 */
static int ns16x50_io_write16(
    struct vuart_ns16x50 *vdev, uint32_t reg, uint16_t *data)
{
    uint8_t *regs = vdev->regs;
    uint16_t val = *data;
    int rc = -EINVAL;

    if ( (regs[UART_LCR] & UART_LCR_DLAB) && reg == UART_DLL )
    {
        vdev->regs[NS16X50_REGS_NUM + UART_DLL] = val & UINT8_MAX;
        vdev->regs[NS16X50_REGS_NUM + UART_DLM] = (val >> 8) & UINT8_MAX;
        rc = 0;
    }

    return rc;
}

/*
 * Emulate write access to ns16x50 register.
 */
static int ns16x50_io_write(
    struct vuart_ns16x50 *vdev, uint8_t reg, uint32_t size, uint32_t *data)
{
    int rc;

    switch ( size )
    {
    case 1:
        rc = ns16x50_io_write8(vdev, reg, (uint8_t *)data);
        break;

    case 2:
        rc = ns16x50_io_write16(vdev, reg, (uint16_t *)data);
        break;

    default:
        rc = -EINVAL;
        break;
    }

    return rc;
}

/*
 * Emulate 8-bit read access to ns16x50 register.
 */
static int ns16x50_io_read8(
    struct vuart_ns16x50 *vdev, uint32_t reg, uint8_t *data)
{
    uint8_t *regs = vdev->regs;
    uint8_t val = UINT8_MAX;
    int rc = 0;

    switch ( reg )
    {
    case UART_RBR: /* DLAB=0 --> UART_RBR, DLAB=1 --> UART_DLL */
        /* DLAB=1 */
        if ( regs[UART_LCR] & UART_LCR_DLAB )
        {
            val = regs[NS16X50_REGS_NUM + UART_DLL];
            break;
        }

        /* DLAB=0 */
        if ( !ns16x50_is_tranceiver_enabled(vdev) )
            break;

        /* NB: do not forget to clear overrun condition */
        regs[UART_LSR] &= ~UART_LSR_OE;

        if ( ns16x50_fifo_rx_getchar(vdev, &val) )
            regs[UART_LSR] &= ~UART_LSR_DR;
        else
            regs[UART_LSR] |= UART_LSR_DR;

        break;

    case UART_IER: /* DLAB=0 --> UART_IER, DLAB=1 --> UART_DLM */
        /* DLAB=1 */
        if ( regs[UART_LCR] & UART_LCR_DLAB )
        {
            val = regs[NS16X50_REGS_NUM + UART_DLM];
            break;
        }

        /* DLAB=0 */
        val = regs[UART_IER];
        break;

    case UART_IIR: /* RO */
        val = ns16x50_iir_get(vdev);

        /*
         * Reading IIR when THRE is the reported reason clears the
         * THRE interrupt latch.
         */
        if ( (val & UART_IIR_IMA) == UART_IIR_THR )
            vdev->thr_pending = false;

        break;

    case UART_LCR:
        val = regs[UART_LCR];
        break;

    case UART_MCR:
        val = regs[UART_MCR];
        break;

    case UART_LSR:
        val = regs[UART_LSR];
        regs[UART_LSR] = val & ~UART_LSR_MASK;
        break;

    case UART_MSR:
        val = regs[UART_MSR];
        regs[UART_MSR] &= ~UART_MSR_CHANGE;
        break;

    case UART_SCR:
        val = regs[UART_SCR];
        break;

    default:
        rc = -EINVAL;
        break;
    }

    *data = val;

    ns16x50_irq_check(vdev);

    return rc;
}

/*
 * Emulate 16-bit read access to ns16x50 register.
 */
static int ns16x50_io_read16(
    struct vuart_ns16x50 *vdev, uint32_t reg, uint16_t *data)
{
    uint8_t *regs = vdev->regs;
    uint16_t val = UINT16_MAX;
    int rc = -EINVAL;

    if ( (regs[UART_LCR] & UART_LCR_DLAB) && reg == UART_DLL )
    {
        val = vdev->regs[NS16X50_REGS_NUM + UART_DLM] << 8 |
              vdev->regs[NS16X50_REGS_NUM + UART_DLL];
        rc = 0;
    }

    *data = val;

    return rc;
}

/*
 * Emulate read access to ns16x50 register.
 */
static int ns16x50_io_read(
    struct vuart_ns16x50 *vdev, uint8_t reg, uint32_t size, uint32_t *data)
{
    int rc;

    switch ( size )
    {
    case 1:
        rc = ns16x50_io_read8(vdev, reg, (uint8_t *)data);
        break;

    case 2:
        rc = ns16x50_io_read16(vdev, reg, (uint16_t *)data);
        break;

    default:
        *data = UINT32_MAX;
        rc = -EINVAL;
        break;
    }

    return rc;
}

static void cf_check ns16x50_dump_state(void *arg)
{
#ifdef CONFIG_VUART_NS16X50_DEBUG
    struct vuart_ns16x50 *vdev = arg;
    const struct domain *d;
    const struct vuart_info *info;
    const struct xencons_interface *cons;
    const uint8_t *regs;
    unsigned long flags;

    ASSERT(vdev);

    /* Allow printing state in case of a deadlock. */
    if ( !ns16x50_trylock(vdev, &flags) )
        return;

    d = vdev->owner;
    info = vdev->info;
    cons = &vdev->cons;
    regs = &vdev->regs[0];

    printk("Virtual " pr_prefix " (%s) %s 0x%"PRIx64" IRQ#%d owner %pd\n",
            vdev->name, IS_ENABLED(CONFIG_X86) ? "I/O port" : "MMIO",
            info->base_addr, info->irq, d);

    printk("  RX FIFO size %ld in_prod %d in_cons %d used %d\n",
            ARRAY_SIZE(cons->in), cons->in_prod, cons->in_cons,
            cons->in_prod - cons->in_cons);

    printk("  TX FIFO size %ld out_prod %d out_cons %d used %d\n",
            ARRAY_SIZE(cons->out), cons->out_prod, cons->out_cons,
            cons->out_prod - cons->out_cons);

    printk("  %02"PRIx8" RBR %02"PRIx8" THR %02"PRIx8" DLL %02"PRIx8" DLM %02"PRIx8"\n",
            UART_RBR,
            cons->in[MASK_XENCONS_IDX(cons->in_prod, cons->in)],
            cons->out[MASK_XENCONS_IDX(cons->out_prod, cons->out)],
            regs[NS16X50_REGS_NUM + UART_DLL],
            regs[NS16X50_REGS_NUM + UART_DLM]);

    printk("  %02"PRIx8" IER %02"PRIx8"\n", UART_IER, regs[UART_IER]);

    printk("  %02"PRIx8" FCR %02"PRIx8" IIR %02"PRIx8"\n",
            UART_FCR, regs[UART_FCR], ns16x50_iir_get(vdev));

    printk("  %02"PRIx8" LCR %02"PRIx8"\n", UART_LCR, regs[UART_LCR]);
    printk("  %02"PRIx8" MCR %02"PRIx8"\n", UART_MCR, regs[UART_MCR]);
    printk("  %02"PRIx8" LSR %02"PRIx8"\n", UART_LSR, regs[UART_LSR]);
    printk("  %02"PRIx8" MSR %02"PRIx8"\n", UART_MSR, regs[UART_MSR]);
    printk("  %02"PRIx8" SCR %02"PRIx8"\n", UART_SCR, regs[UART_SCR]);

    ns16x50_unlock(vdev, &flags);
#endif /* CONFIG_VUART_NS16X50_DEBUG */
}

/*
 * Emulate access to ns16x50 register, at I/O port or guest physical address
 * @addr.
 */
static void ns16x50_access(int dir, unsigned long addr, unsigned int size,
                           uint32_t *data)
{
    const char op = (dir == IOREQ_WRITE) ? 'W' : 'R';
    struct domain *d = rcu_lock_current_domain();
    struct vuart *vuart = vuart_find_by_io_range(d, addr, size);
    struct vuart_ns16x50 *vdev = NULL;
    const struct domain *owner;
    const struct vuart_info *info;
    unsigned long flags;
    uint32_t reg;
    int rc;

    if ( !vuart )
    {
        printk(XENLOG_ERR "%c io 0x%04lx %d: not initialized\n",
               op, addr, size);

        ASSERT_UNREACHABLE();
        goto out;
    }

    vdev = vuart->vdev;
    ASSERT(vdev);

    ns16x50_lock(vdev, &flags);

    owner = vuart->owner;
    ASSERT(owner);

    if ( d != owner )
    {
        ns16x50_err(vdev, "%c io 0x%04lx %d: does not match current domain %pd\n",
                    op, addr, size, d);

        ASSERT_UNREACHABLE();
        goto out_unlock;
    }

    info = vuart->info;
    ASSERT(info);

    reg = addr - info->base_addr;
    if ( !IS_ALIGNED(reg, size) )
    {
        ns16x50_err(vdev, "%c 0x%04lx %d: unaligned access\n",
                    op, addr, size);
        goto out_unlock;
    }

    if ( reg >= NS16X50_REGS_NUM )
    {
        ns16x50_err(vdev, "%c io 0x%04lx %d: LCR=%02x %02"PRIx32" 0x%08"PRIx32": not implemented\n",
                    op, addr, size, vdev->regs[UART_LCR], reg, *data);
        goto out_unlock;
    }

    if ( dir == IOREQ_WRITE )
        rc = ns16x50_io_write(vdev, reg, size, data);
    else
        rc = ns16x50_io_read(vdev, reg, size, data);


    if ( ns16x50_log_level >= 3 )
        ns16x50_dump_state(vdev);

    if ( rc == 0 )
        ns16x50_debug(vdev, "%c 0x%04lx %d: LCR=%02x %02"PRIx32" 0x%08"PRIx32"\n",
                      op, addr, size, vdev->regs[UART_LCR], reg, *data);
    else
        ns16x50_err(vdev, "%c 0x%04lx %d: LCR=%02x %02"PRIx32" 0x%08"PRIx32": unsupported access\n",
                    op, addr, size, vdev->regs[UART_LCR], reg, *data);

out_unlock:
    ns16x50_unlock(vdev, &flags);
out:
    rcu_unlock_domain(d);
}

#ifdef CONFIG_X86
/*
 * Emulate I/O access to ns16x50 register.
 * Note, emulation always returns X86EMUL_OKAY, once I/O port trap is enabled.
 */
static int cf_check ns16x50_io_handle(
    int dir, unsigned int addr, unsigned int size, uint32_t *data)
{
    ns16x50_access(dir, addr, size, data);

    return X86EMUL_OKAY;
}
#else
/*
 * Emulate MMIO access to ns16x50 register.
 * Note, as on x86, the access is always reported as handled, a bad one being
 * only logged.
 */
static enum io_state cf_check ns16x50_mmio_read(struct vcpu *v,
                                                mmio_info_t *info)
{
    uint32_t data = 0;

    ns16x50_access(IOREQ_READ, info->gpa, info->len, &data);
    info->data = data;

    return IO_HANDLED;
}

static enum io_state cf_check ns16x50_mmio_write(struct vcpu *v,
                                                 const mmio_info_t *info)
{
    uint32_t data = info->data;

    ns16x50_access(IOREQ_WRITE, info->gpa, info->len, &data);

    return IO_HANDLED;
}

static const struct mmio_handler_ops ns16x50_mmio_ops = {
    .read  = ns16x50_mmio_read,
    .write = ns16x50_mmio_write,
};
#endif /* CONFIG_X86 */

static void ns16x50_reset(struct vuart_ns16x50 *vdev)
{
    const uint16_t divisor = (UART_CLOCK_HZ / 115200) >> 4;

    memset(vdev->regs, 0, sizeof(vdev->regs));
    vdev->irq_asserted = false;
    vdev->thr_pending = false;

    vdev->regs[UART_LSR] = UART_LSR_THRE | UART_LSR_TEMT;
    vdev->regs[UART_MSR] = UART_MSR_DCD |
                           UART_MSR_DSR |
                           UART_MSR_CTS;

    /* NB: report 115200 baud rate. */
    vdev->regs[NS16X50_REGS_NUM + UART_DLL] = divisor & UINT8_MAX;
    vdev->regs[NS16X50_REGS_NUM + UART_DLM] = (divisor >> 8) & UINT8_MAX;
}

static int ns16x50_init(void *arg)
{
    struct vuart_ns16x50 *vdev = arg;
    const struct vuart_info *info;
    struct domain *d;
    int rc;

    ASSERT(vdev);

    d = vdev->owner;
    info = vdev->info;

#ifdef CONFIG_X86
    /* Disallow sharing physical I/O port */
    rc = ioports_deny_access(d, info->base_addr,
                             info->base_addr + info->size - 1);
    if ( rc )
    {
        ns16x50_err(info, " virtual I/O port range [0x%04lx..0x%04lx]: conflict w/ physical range\n",
                    info->base_addr, info->base_addr + info->size - 1);
        return rc;
    }

    /* Disallow sharing physical IRQ */
    rc = irq_deny_access(d, info->irq);
    if ( rc )
    {
        ns16x50_err(info, "virtual IRQ#%d: conflict w/ physical IRQ: %d\n",
                    info->irq, rc);
        return rc;
    }

    /* Claim virtual IRQ */
    write_lock(&d->event_lock);
    rc = domain_emuirq_claim(d, info->irq);
    write_unlock(&d->event_lock);
    if ( rc )
    {
        ns16x50_err(info, "virtual IRQ#%d: cannot claim: %d\n",
                    info->irq, rc);
        return rc;
    }
#endif /* CONFIG_X86 */

    ns16x50_reset(vdev);

    ns16x50_irq_check(vdev);

#ifdef CONFIG_X86
    register_portio_handler(d, info->base_addr, info->size, ns16x50_io_handle);
#else
    /*
     * The virtual IRQ is a vINTC source which the caller of vuart_init() has
     * reserved (see vintc_reserve_virq()), and there is no physical one to
     * deny access to.
     */
    rc = register_mmio_handler(d, &ns16x50_mmio_ops, info->base_addr,
                               info->size);
    if ( rc )
    {
        ns16x50_err(info, "MMIO range [%#lx..%#lx]: cannot register: %d\n",
                    info->base_addr, info->base_addr + info->size - 1, rc);
        return rc;
    }
#endif

    return 0;
}

static void cf_check ns16x50_deinit(void *arg)
{
    struct vuart_ns16x50 *vdev = arg;
    const struct vuart_info *info;
    struct domain *d;
    unsigned long flags;
#ifdef CONFIG_X86
    int rc;
#endif

    ASSERT(vdev);

    d = vdev->owner;
    info = vdev->info;

#ifdef CONFIG_X86
    write_lock(&d->event_lock);
    rc = domain_emuirq_unclaim(d, info->irq);
    write_unlock(&d->event_lock);
    if ( rc )
        ns16x50_err(vdev, "virtual IRQ#%d: cannot unclaim: %d\n",
                    info->irq, rc);
#endif

    ns16x50_lock(vdev, &flags);
    ns16x50_fifo_tx_flush(vdev);
    ns16x50_unlock(vdev, &flags);

    /*
     * On RISC-V, the MMIO handler can't be unregistered: it goes away together
     * with the domain.
     */
#ifdef CONFIG_X86
    ioports_permit_access(d, info->base_addr,
                          info->base_addr + info->size - 1);
#endif
}

static void * cf_check ns16x50_alloc(struct domain *d, const struct vuart_info *info)
{
    struct vuart_ns16x50 *vdev;
    int rc;

    if ( IS_ENABLED(CONFIG_X86) && !is_hvm_domain(d) )
    {
        ns16x50_err(info, "not an HVM domain\n");
        return ERR_PTR(-ENOSYS);
    }

    if ( vuart_find_by_io_range(d, info->base_addr, info->size) )
    {
        ns16x50_err(info, "already registered\n");
        return ERR_PTR(-EBUSY);
    }

    vdev = xvzalloc(typeof(*vdev));
    if ( !vdev )
    {
        ns16x50_err(info, "failed to allocate memory\n");
        return ERR_PTR(-ENOMEM);
    }

    spin_lock_init(&vdev->lock);
    vdev->name = info->name;
    vdev->owner = d;
    vdev->info = info;

    rc = ns16x50_init(vdev);
    if ( rc )
    {
        xvfree(vdev);
        return ERR_PTR(rc);
    }

    return vdev;
}

static void cf_check ns16x50_free(void *arg)
{
    if ( arg )
        ns16x50_deinit(arg);

    xvfree(arg);
}

static int cf_check ns16x50_put_rx(void *arg, char ch)
{
    struct vuart_ns16x50 *vdev = arg;
    unsigned long flags;
    uint8_t *regs;
    int rc = -EBUSY;

    ASSERT(vdev);

    ns16x50_lock(vdev, &flags);

    regs = vdev->regs;

    if ( vdev->regs[UART_LCR] & UART_LCR_DLAB )
        ns16x50_debug(vdev, "THR/RBR access disabled: DLAB=1\n");
    else if ( !ns16x50_is_tranceiver_enabled(vdev) )
        ns16x50_debug(vdev, "THR/RBR access disabled: DLAB=0 DLL=0\n");
    else if ( regs[UART_MCR] & UART_MCR_LOOP )
        ns16x50_debug(vdev, "THR/RBR access disabled: DLAB=0 loopback mode\n");
    else
    {
        const struct domain *d = vdev->owner;

        /*
         * Echo the user input on Xen console iff Xen console input is owned
         * by ns16x50 domain.
         * NB: use 'console_timestamps=none' to disable Xen timestamps.
         */
        if ( is_console_printable(ch) )
            guest_printk(d, "%c", ch);

        if ( ns16x50_fifo_rx_putchar(vdev, ch) )
            regs[UART_LSR] |= UART_LSR_OE;

        regs[UART_LSR] |= UART_LSR_DR;

        /* TODO: check FCR when to fire an interrupt */
        ns16x50_irq_check(vdev);

        rc = 0;
    }

    ns16x50_unlock(vdev, &flags);
    if ( ns16x50_log_level >= 3 )
        ns16x50_dump_state(vdev);

    return rc;
}

/*
 * Add the node of the UART, as described by the "ns16550a" binding, to the
 * device tree of the domain being constructed.
 */
static int __init cf_check ns16x50_add_node(void *arg,
                                            struct kernel_info *kinfo)
{
#ifdef CONFIG_DOM0LESS_BOOT
    const struct vuart_ns16x50 *vdev = arg;
    const struct vuart_info *info = vdev->info;
    void *fdt = kinfo->fdt;
    __be32 reg[GUEST_ROOT_ADDRESS_CELLS + GUEST_ROOT_SIZE_CELLS];
    __be32 *cells = reg;
    int res;

    res = domain_fdt_begin_node(fdt, "serial", info->base_addr);
    if ( res )
        return res;

    res = fdt_property_string(fdt, "compatible", "ns16550a");
    if ( res )
        return res;

    dt_child_set_range(&cells, GUEST_ROOT_ADDRESS_CELLS, GUEST_ROOT_SIZE_CELLS,
                       info->base_addr, info->size);

    res = fdt_property(fdt, "reg", reg, sizeof(reg));
    if ( res )
        return res;

    /* The registers are a byte wide each, and follow one another. */
    res = fdt_property_cell(fdt, "reg-shift", 0);
    if ( res )
        return res;

    res = fdt_property_cell(fdt, "reg-io-width", 1);
    if ( res )
        return res;

    /* The divisor ns16x50_reset() sets is for 115200 baud at this clock. */
    res = fdt_property_cell(fdt, "clock-frequency", UART_CLOCK_HZ);
    if ( res )
        return res;

    res = fdt_property_cell(fdt, "current-speed", 115200);
    if ( res )
        return res;

    /*
     * The line is asserted for as long as an enabled interrupt is pending,
     * see ns16x50_irq_check().
     */
    res = domain_fdt_property_irq(kinfo, info->irq, DT_IRQ_TYPE_LEVEL_HIGH);
    if ( res )
        return res;

    return fdt_end_node(fdt);
#else
    return 0;
#endif /* CONFIG_DOM0LESS_BOOT */
}

#define ns16x50_emulator                \
{                                       \
    .compatible = "ns16550",            \
    .alloc      = ns16x50_alloc,        \
    .free       = ns16x50_free,         \
    .dump_state = ns16x50_dump_state,   \
    .put_rx     = ns16x50_put_rx,       \
    .add_node   = ns16x50_add_node,     \
}

VUART_REGISTER(ns16x50, ns16x50_emulator);

/*
 * Local variables:
 * mode: C
 * c-file-style: "BSD"
 * c-basic-offset: 4
 * indent-tabs-mode: nil
 * End:
 */
