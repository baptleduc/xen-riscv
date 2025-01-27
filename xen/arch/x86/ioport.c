/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Guest I/O port address space configuration.
 *
 */

#include <xen/domain.h>
#include <xen/param.h>

#include <asm/amd.h>
#include <asm/acpi.h>
#include <asm/io-ports.h>
#include <asm/iocap.h>
#include <asm/pv/shim.h>
#include <asm/setup.h>

static char __initdata opt_dom0_ioports_disable[256] = "";
string_param("dom0_ioports_disable", opt_dom0_ioports_disable);

/*
 * The I/O permission bitmap size.
 * See: comment in nestedhvm_setup()
 */
#define HVM_IOBITMAP_SIZE (3 * PAGE_SIZE)

/* Hide user-defined I/O ports from the guest OS. */
static void process_dom0_ioports_disable(struct domain *dom0)
{
    unsigned long io_from, io_to;
    char *t, *s = opt_dom0_ioports_disable;
    const char *u;

    if ( *s == '\0' )
        return;

    while ( (t = strsep(&s, ",")) != NULL )
    {
        io_from = simple_strtoul(t, &u, 16);
        if ( u == t )
        {
        parse_error:
            printk("Invalid ioport range <%s> "
                   "in dom0_ioports_disable, skipping\n", t);
            continue;
        }

        if ( *u == '\0' )
            io_to = io_from;
        else if ( *u == '-' )
            io_to = simple_strtoul(u + 1, &u, 16);
        else
            goto parse_error;

        if ( (*u != '\0') || (io_to < io_from) || (io_to >= 65536) )
            goto parse_error;

        printk("Disabling dom0 access to ioport range %04lx-%04lx\n",
            io_from, io_to);

        if ( ioports_deny_access(dom0, io_from, io_to) != 0 )
            BUG();
    }
}

/* Set the default IO Bitmap. */
int ioports_setup_access(struct domain *d)
{
    unsigned int i, offs;
    int rc;

    if ( pv_shim )
        return 0;

#ifdef CONFIG_HVM
    d->arch.hvm.io_bitmap = _xmalloc(HVM_IOBITMAP_SIZE, PAGE_SIZE);
    if ( d->arch.hvm.io_bitmap == NULL )
        return -ENOMEM;

    memset(d->arch.hvm.io_bitmap, ~0, HVM_IOBITMAP_SIZE);

    if ( !is_hardware_domain(d) )
    {
        /*
         * Allow direct access to the PC debug ports 0x80 and 0xed (they are
         * often used for I/O delays, but the vmexits simply slow things down).
         */
        if ( hvm_port80_allowed )
            __clear_bit(0x80, d->arch.hvm.io_bitmap);

        __clear_bit(0xed, d->arch.hvm.io_bitmap);

        return 0;
    }
#endif

    /* The hardware domain is initially permitted full I/O capabilities. */
    rc = ioports_permit_access(d, 0, 0xFFFF);

    /* Modify I/O port access permissions. */

    for ( offs = 0, i = ISOLATE_LSB(i8259A_alias_mask) ?: 2;
          offs <= i8259A_alias_mask; offs += i )
    {
        if ( offs & ~i8259A_alias_mask )
            continue;
        /* Master Interrupt Controller (PIC). */
        rc |= ioports_deny_access(d, 0x20 + offs, 0x21 + offs);
        /* Slave Interrupt Controller (PIC). */
        rc |= ioports_deny_access(d, 0xA0 + offs, 0xA1 + offs);
    }

    /* ELCR of both PICs. */
    rc |= ioports_deny_access(d, 0x4D0, 0x4D1);

    /* Interval Timer (PIT). */
    for ( offs = 0, i = ISOLATE_LSB(pit_alias_mask) ?: 4;
          offs <= pit_alias_mask; offs += i )
        if ( !(offs & ~pit_alias_mask) )
            rc |= ioports_deny_access(d, PIT_CH0 + offs, PIT_MODE + offs);

    /* PIT Channel 2 / PC Speaker Control. */
    rc |= ioports_deny_access(d, 0x61, 0x61);

    /* INIT# and alternative A20M# control. */
    rc |= ioports_deny_access(d, 0x92, 0x92);

    /* IGNNE# control. */
    rc |= ioports_deny_access(d, 0xF0, 0xF0);

    /* ACPI PM Timer. */
    if ( pmtmr_ioport )
        rc |= ioports_deny_access(d, pmtmr_ioport, pmtmr_ioport + 3);

    /* Reset control. */
    rc |= ioports_deny_access(d, 0xCF9, 0xCF9);

    /* PCI configuration space (NB. 0xCF8 has special treatment). */
    rc |= ioports_deny_access(d, 0xCFC, 0xCFF);

#ifdef CONFIG_HVM
    if ( is_hvm_domain(d) )
    {
        /* ISA DMA controller, channels 0-3 (incl possible aliases). */
        rc |= ioports_deny_access(d, 0x00, 0x1F);
        /* ISA DMA controller, page registers (incl various reserved ones). */
        rc |= ioports_deny_access(d, 0x80 + !!hvm_port80_allowed, 0x8F);
        /* ISA DMA controller, channels 4-7 (incl usual aliases). */
        rc |= ioports_deny_access(d, 0xC0, 0xDF);

        /* HVM debug console IO port. */
        rc |= ioports_deny_access(d, XEN_HVM_DEBUGCONS_IOPORT,
                                  XEN_HVM_DEBUGCONS_IOPORT);
        if ( amd_acpi_c1e_quirk )
            rc |= ioports_deny_access(d, acpi_smi_cmd, acpi_smi_cmd);
    }
#endif

    /* Command-line I/O ranges. */
    process_dom0_ioports_disable(d);

    return rc;
}

void ioports_release_access(struct domain *d)
{
    if ( !pv_shim )
        XFREE(d->arch.hvm.io_bitmap);
}
