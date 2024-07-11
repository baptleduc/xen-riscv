/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * xen/arch/riscv/vtimer.c
 *
 * RISC-V Virtual Timer emulation support
 * 
 * Copyright (c) 2022 Xie Xun <xiexun162534@gmail.com>
 *
 * Based on xen/arch/arm/vtimer.c
 * Ian Campbell <ian.campbell@citrix.com>
 * Copyright (c) 2011 Citrix Systems
 */

#include <xen/timer.h>
#include <xen/sched.h>
#include <asm/domain.h>
#include <asm/event.h>
#include <asm/time.h>
#include <asm/sbi.h>

int domain_vtimer_init(struct domain *d, struct xen_arch_domainconfig *config)
{
    printk("%s: to be implemented\n", __func__);

    return 0;
}

static void vtimer_expired(void *data)
{
    struct vtimer *t = data;

    send_timer_event(t->v);

    vcpu_kick(t->v);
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

void vtimer_save(struct vcpu *v)
{
    /* Do nothing */
    // set_timer(&v->arch.vtimer.timer, v->arch.vtimer.timer.expires);
}

void vtimer_restore(struct vcpu *v)
{
    // static int i;

    stop_timer(&v->arch.vtimer.timer);
    migrate_timer(&v->arch.vtimer.timer, v->processor);

    if ( v->arch.hvip & MIP_VSTIP )
    {
        // if ( !( i++ % 100 ) )
        //     printk("vcpu%d the timer was set before\n", v->vcpu_id);
        return;
    }

    set_timer(&v->arch.vtimer.timer, v->arch.vtimer.timer.expires);
}

void vtimer_set_timer(struct vtimer *t, uint64_t ticks)
{
    s_time_t expires = ticks_to_ns(ticks - boot_count);

    // {
    //     static bool cpus_online = false;

    //     if ( t->v->vcpu_id == 1 )
    //     {
    //         cpus_online = true;
    //     }

    //     if ( cpus_online && ( t->v->vcpu_id == 0 ) )
    //     {
    //         printk("%s: cpu%d\n", __func__, t->v->vcpu_id);
    //     }
    // }

    if ( ticks == ((uint64_t)~0ULL) )
    {
        stop_timer(&t->timer);
        t->v->arch.hvip &= ~MIP_VSTIP;

        return;
    }

    /* clear pending timer interrupt */
    t->v->arch.hvip &= ~MIP_VSTIP;

    set_timer(&t->timer, expires);
}
