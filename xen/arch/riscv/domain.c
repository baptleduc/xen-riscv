/* SPDX-License-Identifier: GPL-2.0-only */

#include <xen/mm.h>
#include <xen/sched.h>

static void continue_new_vcpu(struct vcpu *prev)
{
    BUG_ON("unimplemented\n");
}

int arch_vcpu_create(struct vcpu *v)
{
    int rc = 0;

    BUILD_BUG_ON(sizeof(struct cpu_info) > STACK_SIZE);

    v->arch.stack = alloc_xenheap_pages(STACK_ORDER, MEMF_node(vcpu_to_node(v)));
    if ( !v->arch.stack )
        return -ENOMEM;

    v->arch.cpu_info = (struct cpu_info *)(v->arch.stack
                                           + STACK_SIZE
                                           - sizeof(struct cpu_info));
    memset(v->arch.cpu_info, 0, sizeof(*v->arch.cpu_info));

    v->arch.xen_saved_context.sp = (register_t)v->arch.cpu_info;
    v->arch.xen_saved_context.ra = (register_t)continue_new_vcpu;

    printk("Create vCPU with sp=%#lx, pc=%#lx, cpu_info(%#lx)\n",
           v->arch.xen_saved_context.sp, v->arch.xen_saved_context.ra,
           (unsigned long)v->arch.cpu_info);

    /* Idle VCPUs don't need the rest of this setup */
    if ( is_idle_vcpu(v) )
        return rc;

    /*
     * As the vtimer and interrupt controller (IC) are not yet implemented,
     * return an error.
     *
     * TODO: Drop this once the vtimer and IC are implemented.
     */
    rc = -EOPNOTSUPP;
    goto fail;

    return rc;

 fail:
    arch_vcpu_destroy(v);
    return rc;
}

void arch_vcpu_destroy(struct vcpu *v)
{
    free_xenheap_pages(v->arch.stack, STACK_ORDER);
}
