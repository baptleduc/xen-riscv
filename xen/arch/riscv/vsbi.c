/* SPDX-License-Identifier: MIT */
/*
 * xen/arch/riscv/vsbi.c
 *
 * Handle sbi calls from guest
 *
 * Copyright (c) 2024 Microchip.
 *
 */
#include "asm/current.h"
#include "public/xen.h"
#include <xen/sched.h>

#include <asm/event.h>
#include <asm/processor.h>
#include <asm/sbi.h>
#include <asm/vsbi.h>
#include <asm/vtimer.h>
#include <xen/hypercall.h>

static int vsbi_timer_set(struct vcpu *v, struct cpu_user_regs *regs)
{
    vtimer_set_timer(&v->arch.vtimer, regs->a0);
    return SBI_SUCCESS;
}

static int vsbi_ext_base(struct cpu_user_regs *regs)
{
    unsigned long fid = regs->a6;
    int ret = SBI_SUCCESS;

    switch (fid)
    {
    case SBI_EXT_BASE_GET_SPEC_VERSION:
        regs->a1 = sbi_spec_version;
        break;
    case SBI_EXT_BASE_GET_IMP_ID:
        regs->a1 = sbi_fw_id;
        break;
    case SBI_EXT_BASE_GET_IMP_VERSION:
        regs->a1 = sbi_fw_version;
        break;
    case SBI_EXT_BASE_PROBE_EXT:
        regs->a1 = sbi_probe_extension(regs->a0);
        break;
    case SBI_EXT_BASE_GET_MVENDORID:
        regs->a1 = 0;
        break;
    case SBI_EXT_BASE_GET_MARCHID:
        regs->a1 = 0;
        break;
    case SBI_EXT_BASE_GET_MIMPID:
        regs->a1 = 7;
       break;

    default:
        printk("%s: Unsupport FID #%ld\n", __func__, fid);
        return SBI_ERR_NOT_SUPPORTED;
    }
    return ret;
}

static int vsbi_rfence(struct cpu_user_regs *regs)
{
    unsigned long fid = regs->a6;

    switch (fid)
    {
    case SBI_EXT_RFENCE_REMOTE_FENCE_I:
        sbi_remote_fence_i((const unsigned long *)&regs->a0);
        return SBI_SUCCESS;
    case SBI_EXT_RFENCE_REMOTE_SFENCE_VMA:
        sbi_remote_sfence_vma(&regs->a0, regs->a1, regs->a2);
        return SBI_SUCCESS;

    default:
        printk("%s: Unsupport FID #%ld\n", __func__, fid);
        return SBI_ERR_NOT_SUPPORTED;
    }
}

static int vsbi_ext_hsm(struct vcpu *vcpu, struct cpu_user_regs *regs)
{
    unsigned long fid = regs->a6;
    struct domain *d = vcpu->domain;
    struct vcpu *rvcpu = NULL;

    switch (fid)
    {
    case SBI_EXT_HSM_HART_START:
        for ( int i = 0; i < d->max_vcpus; i++ )
        {
            if ( d->vcpu[i]->vcpu_id == regs->a0 )
            {
                rvcpu = d->vcpu[i];
                break;
            }
        }

        if ( !rvcpu ||
             rvcpu == vcpu ||
             rvcpu->runstate.state == RUNSTATE_blocked )
                return SBI_ERR_INVALID_PARAM;

        /* TODO: check if address is valid SBI_ERR_INVALID_ADDRESS */
        if(rvcpu->runstate.state == RUNSTATE_running)
            return SBI_ERR_ALREADY_AVAILABLE;

        if ( cpu_physical_id(vcpu->processor) != cpu_physical_id(rvcpu->processor) )
        {
            clear_bit(_VPF_down, &rvcpu->pause_flags);
            set_bit(_VPF_blocked, &rvcpu->pause_flags);
            guest_regs(rvcpu)->a0 = rvcpu->vcpu_id;
            guest_regs(rvcpu)->a1 = regs->a2;
            guest_regs(rvcpu)->sepc = regs->a1;
            vcpu_kick(rvcpu);
        }

        return SBI_SUCCESS;

    case SBI_EXT_HSM_HART_STOP:
    case SBI_EXT_HSM_HART_STATUS:
    case SBI_EXT_HSM_HART_SUSPEND:
    default:
        printk("%s: Unsupport FID #%ld\n", __func__, fid);
        return SBI_ERR_NOT_SUPPORTED;
    }
}

void hypercall_handler(struct cpu_user_regs *regs)
{
    unsigned long hid = regs->a6;
    current->hcall_preempted = false;

    switch ( hid )
    {
    /*
     * Specific hypercall handling is not included atm.
     * These will be added gradually as new functions which rely on hypercall mechanism are introduced (e.g. xl commands).
     * Case bellow is an example of handler call for xl version functions.
     */
    case __HYPERVISOR_xen_version:
        call_handlers_riscv(regs->a6, regs->a0, regs->a1, regs->a2, regs->a3, regs->a4, regs->a5);
        break;
    case __HYPERVISOR_event_channel_op:
        call_handlers_riscv(regs->a6, regs->a0, regs->a1, regs->a2, regs->a3, regs->a4, regs->a5);
        break;
    case __HYPERVISOR_hvm_op:
        call_handlers_riscv(regs->a6, regs->a0, regs->a1, regs->a2, regs->a3, regs->a4, regs->a5);
        break;
    case __HYPERVISOR_console_io:
        call_handlers_riscv(regs->a6, regs->a0, regs->a1, regs->a2, regs->a3, regs->a4, regs->a5);
        break;
    case __HYPERVISOR_memory_op:
        call_handlers_riscv(regs->a6, regs->a0, regs->a1, regs->a2, regs->a3, regs->a4, regs->a5);
        break;
    case __HYPERVISOR_vcpu_op:
        call_handlers_riscv(regs->a6, regs->a0, regs->a1, regs->a2, regs->a3, regs->a4, regs->a5);
        break;
    case __HYPERVISOR_sysctl:
        call_handlers_riscv(regs->a6, regs->a0, regs->a1, regs->a2, regs->a3, regs->a4, regs->a5);
        break;
    case __HYPERVISOR_domctl:
        call_handlers_riscv(regs->a6, regs->a0, regs->a1, regs->a2, regs->a3, regs->a4, regs->a5);
        break;
    case __HYPERVISOR_xsm_op:
        call_handlers_riscv(regs->a6, regs->a0, regs->a1, regs->a2, regs->a3, regs->a4, regs->a5);
        break;
    case __HYPERVISOR_multicall:
        call_handlers_riscv(regs->a6, regs->a0, regs->a1, regs->a2, regs->a3, regs->a4, regs->a5);
        break;
    case __HYPERVISOR_grant_table_op:
        call_handlers_riscv(regs->a6, regs->a0, regs->a1, regs->a2, regs->a3, regs->a4, regs->a5);
        break;
    default:
        printk("Not supported, %ld\n", hid);
        regs->a0 = SBI_ERR_NOT_SUPPORTED;
        break;
    }
    if (current->hcall_preempted)
        regs->sepc -= 4;
}

void vsbi_handle_ecall(struct vcpu *vcpu, struct cpu_user_regs *regs)
{
    unsigned long eid = regs->a7;

    switch ( eid )
    {
    case SBI_EXT_TIME:
    case SBI_EXT_0_1_SET_TIMER:
        regs->a0 = vsbi_timer_set(vcpu, regs);
        break;
    case SBI_EXT_0_1_CONSOLE_PUTCHAR:
        vsbi_uart_putchar(regs);
        break;
    case SBI_EXT_0_1_CONSOLE_GETCHAR:
        vsbi_uart_getchar(regs);
        break;
    case SBI_EXT_0_1_CLEAR_IPI:
        printk("%s:%d: unimplemented: SBI_EXT_0_1_CLEAR_IPI\n",
               __FILE__, __LINE__);
        regs->a0 = SBI_ERR_NOT_SUPPORTED;
        break;
    case SBI_EXT_0_1_SEND_IPI:
        printk("%s:%d: unimplemented: SBI_EXT_0_1_SEND_IPI\n",
               __FILE__, __LINE__);
        regs->a0 = SBI_ERR_NOT_SUPPORTED;
        break;
    case SBI_EXT_0_1_SHUTDOWN:
        printk("%s:%d: unimplemented: SBI_EXT_0_1_SHUTDOWN\n",
               __FILE__, __LINE__);
        regs->a0 = SBI_ERR_NOT_SUPPORTED;
        break;
    case SBI_EXT_0_1_REMOTE_FENCE_I:
        printk("%s:%d: unimplemented: SBI_EXT_0_1_REMOTE_FENCE_I\n",
               __FILE__, __LINE__);
        regs->a0 = SBI_ERR_NOT_SUPPORTED;
        break;
    case SBI_EXT_0_1_REMOTE_SFENCE_VMA:
        printk("%s:%d: unimplemented: SBI_EXT_0_1_REMOTE_SFENCE_VMA\n",
               __FILE__, __LINE__);
        regs->a0 = SBI_ERR_NOT_SUPPORTED;
        break;
    case SBI_EXT_0_1_REMOTE_SFENCE_VMA_ASID:
        printk("%s:%d: unimplemented: SBI_EXT_0_1_REMOTE_SFENCE_VMA_ASID\n",
               __FILE__, __LINE__);
        regs->a0 = SBI_ERR_NOT_SUPPORTED;
        break;
    case SBI_EXT_BASE:
        regs->a0 = vsbi_ext_base(regs);
        break;
    case SBI_EXT_RFENCE:
        regs->a0 = vsbi_rfence(regs);
        break;
    case SBI_EXT_HSM:
        regs->a0 = vsbi_ext_hsm(vcpu, regs);
        break;
    case SBI_EXT_HYPERCALL:
        hypercall_handler(regs);
        break;
    default:
        printk("UNKNOWN Guest SBI extension id 0x%lx, FID #%lu\n", eid, regs->a1);
        regs->a0 = SBI_ERR_NOT_SUPPORTED;
        break;
    };

    /* advance sepc */
    regs->sepc += 4;
}
