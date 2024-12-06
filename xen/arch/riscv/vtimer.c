/* SPDX-License-Identifier: GPL-2.0-only */

#include <xen/sched.h>

#include <public/xen.h>

#include <asm/vtimer.h>

int domain_vtimer_init(struct domain *d, struct xen_arch_domainconfig *config)
{
    /* Nothing to do at the moment */

    return 0;
}

static void vtimer_expired(void *data)
{
    panic("%s: TBD\n", __func__);
}

int vcpu_vtimer_init(struct vcpu *v)
{
    struct vtimer *t = &v->arch.vtimer;

    t->v = v;
    init_timer(&t->timer, vtimer_expired, t, v->processor);

    v->arch.vtimer_initialized = true;

    return 0;
}

void vcpu_timer_destroy(struct vcpu *v)
{
    if ( !v->arch.vtimer_initialized )
        return;

    kill_timer(&v->arch.vtimer.timer);
}
