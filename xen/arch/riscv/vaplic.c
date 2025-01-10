/* SPDX-License-Identifier: MIT */
/*
 * xen/arch/riscv/vaplic.c
 *
 * Virtual RISC-V Advanced Platform-Level Interrupt Controller support
 *
 * Copyright (c) 2024 Microchip.
 *
 */

#include <xen/sched.h>
// #include <xen/types.h>
#include <xen/xmalloc.h>

// #include <asm/aplic.h>
// #include <asm/imsic.h>
// #include <asm/setup.h>
#include <asm/vaplic.h>

struct vaplic* vaplic_alloc(struct vcpu *vcpu)
{
    struct vaplic *v;

    v = xzalloc(struct vaplic);
    if ( !v )
        return NULL;

    // v->base.emulate_load = vaplic_emulate_load;
    // v->base.emulate_store = vaplic_emulate_store;
    // v->base.is_access = vaplic_is_access;
    // v->auth_irq_bmp = vcpu->domain->arch.auth_irq_bmp;

    // if ( vcpu->domain->domain_id != DOMID_IDLE )
    // {
    //     v->guest_file_id = imsic_get_guest_interrupt_file(vcpu->domain);
    //     if ( v->guest_file_id > 0 )
    //     {
    //         vcpu->arch.hgeie = 1 << v->guest_file_id;
    //         vcpu->arch.hstatus |= v->guest_file_id << HSTATUS_VGEIN_SHIFT;
    //         printk(XENLOG_INFO "assigns guest interrupts file %d for domain %u and vcpu %u\n",
    //             v->guest_file_id, vcpu->domain->domain_id, vcpu->vcpu_id);
    //     }
    //     else
    //         printk(XENLOG_ERR "unable to get guest interrupts file for domain %u and vpcu %u\n",
    //             vcpu->domain->domain_id, vcpu->vcpu_id);
    // }

    return v;
}

void vaplic_free(struct vaplic *v)
{
    xfree(v);
}
