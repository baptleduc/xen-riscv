/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * UART emulator framework.
 *
 */

#include <xen/err.h>
#include <xen/sched.h>
#include <xen/vuart.h>
#include <xen/xvmalloc.h>

#define for_each_emulator(e) \
    for ( e = vuart_array_start; e < vuart_array_end; e++ )

extern const struct vuart_emulator vuart_array_start[];
extern const struct vuart_emulator vuart_array_end[];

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

int vuart_init(struct domain *d, const struct vuart_info *info)
{
    const struct vuart_emulator *emulator;
    struct vuart *vuart;
    int rc;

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
 * Local variables:
 * mode: C
 * c-file-style: "BSD"
 * c-basic-offset: 4
 * indent-tabs-mode: nil
 * End:
 */
