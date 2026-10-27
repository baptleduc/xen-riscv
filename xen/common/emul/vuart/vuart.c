/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * UART emulator framework.
 *
 */

#include <xen/ctype.h>
#include <xen/err.h>
#include <xen/param.h>
#include <xen/sched.h>
#include <xen/vuart.h>
#include <xen/xvmalloc.h>

#define for_each_emulator(e) \
    for ( e = vuart_array_start; e < vuart_array_end; e++ )

extern const struct vuart_emulator vuart_array_start[];
extern const struct vuart_emulator vuart_array_end[];

/* Global configuration via command line. */
static domid_t __read_mostly opt_vuart_domid = DOMID_INVALID;
static const struct vuart_info * __read_mostly opt_vuart_info;

#if defined(CONFIG_VUART_NS16X50) && defined(CONFIG_X86)
#define VUART_COMPAT    "ns16550"
#define VUART_NAME      "com1"
#else
#define VUART_COMPAT    ""
#define VUART_NAME      ""
#endif

#define VUART(c,n,p,s,i) { \
    .compatible = c, \
    .name = n, \
    .flags = VUART_CONSOLE_INPUT, \
    .base_addr = p, \
    .size = s, \
    .irq = i, \
}

static const struct vuart_info vuart_supported[] =
{
#if defined(CONFIG_VUART_NS16X50) && defined(CONFIG_X86)
    VUART("ns16550", "com1", 0x3f8, 8, 4),
    VUART("ns16550", "com2", 0x2f8, 8, 3),
    VUART("ns16550", "com3", 0x3fe, 8, 4),
    VUART("ns16550", "com4", 0x2fe, 8, 3),
#endif
};

static int __init cf_check vuart_parse_cmdline(const char *s)
{
    const char *compat = VUART_COMPAT;
    size_t compat_len = strlen(VUART_COMPAT);
    const char *name = VUART_NAME;
    size_t name_len = strlen(VUART_NAME);
    const char *end;
    domid_t domid;
    unsigned int i;

    /* vuart=domid:compatible,name */
    if ( !isdigit(*s) )
        return -EINVAL;

    domid = simple_strtoul(s, &end, 0);
    if ( domid >= DOMID_FIRST_RESERVED )
        return -EINVAL;

    if ( *end == '\0' )
        goto match_defaults;

    if ( *end != ':' )
        return -EINVAL;

    compat = end + 1;

    while ( *end && *end != ',' )
        end++;
    if ( *end != ',' )
        return -EINVAL;

    compat_len = end - compat;
    if ( !compat_len )
        return -EINVAL;

    name = end + 1;
    name_len = strlen(name);
    if ( !name_len )
        return -EINVAL;

 match_defaults:
    for ( i = 0; i < ARRAY_SIZE(vuart_supported); i++ )
    {
        if ( compat_len != strlen(vuart_supported[i].compatible) ||
             strncmp(compat, vuart_supported[i].compatible, compat_len) )
            continue;

        if ( name_len != strlen(vuart_supported[i].name) ||
             strncmp(name, vuart_supported[i].name, name_len) )
            continue;

        opt_vuart_info = &vuart_supported[i];
        opt_vuart_domid = domid;

        return 0;
    }

    return -EINVAL;
}
custom_param("vuart", vuart_parse_cmdline);

static const struct vuart_emulator *
vuart_match_by_compatible(const struct domain *d, const char *compat)
{
    const struct vuart_emulator *emulator;

    for_each_emulator(emulator)
        if ( emulator->compatible &&
             !strncmp(compat, emulator->compatible,
                      strlen(emulator->compatible)) )
            return emulator;

    return NULL;
}

const static struct vuart *
vuart_find_by_flags(const struct domain *d, unsigned int flags)
{
    const struct vuart *vuart = d->console->vuart;

    if ( vuart && (vuart->info->flags & flags) )
        return vuart;

    return NULL;
}

struct vuart *vuart_find_by_io_range(struct domain *d, unsigned long addr,
                                     unsigned long size)
{
    struct vuart *vuart = d->console->vuart;

    if ( vuart &&
         addr >= vuart->info->base_addr &&
         addr + size <= vuart->info->base_addr + vuart->info->size )
        return vuart;

    return NULL;
}

const struct vuart_info *vuart_probe(const struct domain *d)
{
    if ( d->domain_id == opt_vuart_domid )
        return opt_vuart_info;

    return NULL;
}

int vuart_init(struct domain *d, const struct vuart_info *info)
{
    const struct vuart_emulator *emulator;
    struct vuart *vuart;
    int rc;

    if ( !info )
        return 0; /* Nothing to do */

    if ( d->console->vuart )
        return -EBUSY;

    emulator = vuart_match_by_compatible(d, info->compatible);
    if ( !emulator )
        return -ENODEV;

    vuart = xzalloc(typeof(*vuart));
    if ( !vuart )
        return -ENOMEM;

    vuart->info = xvzalloc(typeof(*vuart->info));
    if ( !vuart->info )
    {
        rc = -ENOMEM;
        goto err_out1;
    }
    memcpy(vuart->info, info, sizeof(*info));

    vuart->vdev = emulator->alloc(d, vuart->info);
    if ( IS_ERR(vuart->vdev) )
    {
        rc = PTR_ERR(vuart->vdev);
        goto err_out2;
    }

    vuart->emulator = emulator;
    vuart->owner = d;

    d->console->input_allowed = true;
    d->console->vuart = vuart;

    return 0;

 err_out2:
    xvfree(vuart->info);
 err_out1:
    xvfree(vuart);

    return rc;
}

/*
 * Release any resources taken by UART emulators.
 *
 * NB: no flags are cleared, since currently exit() is called only during
 * domain destroy.
 */
void vuart_deinit(struct domain *d)
{
    struct vuart *vuart = d->console->vuart;

    if ( vuart )
    {
        vuart->emulator->free(vuart->vdev);
        xvfree(vuart->info);
    }

    XVFREE(d->console->vuart);
}

/*
 * Print emulated UART state on the console.
 *
 * Must be called under rcu_lock_domain().
 */
void vuart_dump_state(const struct domain *d)
{
    struct vuart *vuart = d->console->vuart;

    if ( vuart && vuart->emulator->dump_state )
        vuart->emulator->dump_state(vuart->vdev);
}

/*
 * Put character to the first emulated UART's FIFO with the physical console
 * forwarding enabled.
 *
 * Must be called under rcu_lock_domain().
 */
int vuart_put_rx(struct domain *d, char c)
{
    const struct vuart *vuart = vuart_find_by_flags(d, VUART_CONSOLE_INPUT);

    if ( vuart && vuart->emulator->put_rx )
        return vuart->emulator->put_rx(vuart->vdev, c);

    return -ENODEV;
}

bool domain_has_vuart(const struct domain *d)
{
    return vuart_find_by_flags(d, VUART_CONSOLE_INPUT);
}

/*
 * Add the node describing the emulated UART, if the domain has one, to the
 * device tree of the domain being constructed.
 */
int __init vuart_add_node(const struct domain *d, struct kernel_info *kinfo)
{
    const struct vuart *vuart = d->console->vuart;

    if ( vuart && vuart->emulator->add_node )
        return vuart->emulator->add_node(vuart->vdev, kinfo);

    return 0;
}

/*
 * Local variables:
 * mode: C
 * c-file-style: "BSD"
 * c-basic-offset: 4
 * indent-tabs-mode: nil
 * End:
 */
