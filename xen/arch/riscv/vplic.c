/* SPDX-License-Identifier: GPL-2.0-only */

#include <xen/macros.h>
#include <xen/sched.h>
#include <xen/xvmalloc.h>

#include <asm/intc.h>
#include <asm/plic.h>

struct vplic {
    struct vintc vintc;

    struct domain *d;
};

#define to_vplic(d) container_of(d->arch.vintc, struct vplic, vintc)

void domain_vplic_deinit(struct domain *d)
{
    struct vplic *vplic;

    if ( !d->arch.vintc )
        return;

    vplic = to_vplic(d);
    d->arch.vintc = NULL;

    xvfree(vplic);
}

int domain_vplic_init(struct domain *d)
{
    struct vplic *vplic = xvzalloc(typeof(*vplic));

    if ( !vplic )
        return -ENOMEM;

    d->arch.vintc = &vplic->vintc;
    d->arch.vintc->nr_virqs = PLIC_MAX_DEVICES;

    vplic->d = d;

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
