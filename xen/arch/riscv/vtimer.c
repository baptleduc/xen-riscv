/* SPDX-License-Identifier: GPL-2.0-only */

#include <xen/bug.h>
#include <xen/domain.h>
#include <xen/sched.h>
#include <xen/time.h>

#include <public/xen.h>

#include <asm/vtimer.h>

int domain_vtimer_init(struct domain *d, struct xen_arch_domainconfig *config)
{
    /* Nothing to do at the moment */

    return 0;
}

static void vtimer_expired(void *data)
{
    struct vtimer *t = data;

    vcpu_set_interrupt(t->v, IRQ_VS_TIMER);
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

void vtimer_set_timer(struct vtimer *t, const uint64_t ticks)
{
    s_time_t expires = ticks_to_ns(ticks - boot_clock_cycles);

    vcpu_unset_interrupt(t->v, IRQ_VS_TIMER);

    /*
     * According to the RISC-V sbi spec:
     *   If the supervisor wishes to clear the timer interrupt without
     *   scheduling the next timer event, it can either request a timer
     *   interrupt infinitely far into the future (i.e., (uint64_t)-1),
     *   or it can instead mask the timer interrupt by clearing sie.STIE CSR
     *   bit.
     */
    if ( ticks == ((uint64_t)~0ULL) )
    {
        stop_timer(&t->timer);

        return;
    }

    set_timer(&t->timer, expires);
}

void vtimer_save(struct vcpu *p)
{
    ASSERT(!is_idle_vcpu(p));

    /* Nothing to do at the moment as SSTC isn't supported now. */
}

void vtimer_restore(struct vcpu *n)
{
    ASSERT(!is_idle_vcpu(n));

    migrate_timer(&n->arch.vtimer.timer, n->processor);
}
