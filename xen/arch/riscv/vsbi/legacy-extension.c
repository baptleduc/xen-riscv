
/* SPDX-License-Identifier: GPL-2.0-only */

#include <xen/bitops.h>
#include <xen/console.h>
#include <xen/lib.h>
#include <xen/sched.h>

#include <asm/domain.h>
#include <asm/emulate.h>
#include <asm/guest_access.h>
#include <asm/processor.h>
#include <asm/riscv_encoding.h>
#include <asm/traps.h>
#include <asm/vsbi.h>
#include <asm/vtimer.h>

static void vsbi_print_char(char c)
{
    struct domain *currd = current->domain;
    struct domain_console *cons = currd->console;

    if ( !is_console_printable(c) )
        return;

    spin_lock(&cons->lock);
    ASSERT(cons->idx < ARRAY_SIZE(cons->buf));
    if ( c != '\n' )
        cons->buf[cons->idx++] = c;
    if ( (cons->idx == (ARRAY_SIZE(cons->buf) - 1)) || (c == '\n') )
    {
        cons->buf[cons->idx] = '\0';
        guest_printk(currd, XENLOG_G_DEBUG "%s\n", cons->buf);
        cons->idx = 0;
    }
    spin_unlock(&cons->lock);
}

/*
 * Resolve the vCPU mask for legacy SBI IPI/fence calls.
 *
 * If regs->a0 is NULL the caller targets all vCPUs; otherwise it points to a
 * guest VA containing the vCPU mask.
 *
 * Returns true when *vcpu_mask has been populated and the caller may proceed.
 *
 * Returns false when reading the mask from the guest VA faulted: the trap has
 * already been redirected back into the guest, so the caller must break out of
 * its switch case without further processing (*vcpu_mask is meaningless in this
 * case). The same goes for the guest's XLEN, which the mask is read with, not
 * being determinable, in which case the domain has been crashed.
 */
static bool vsbi_get_vcpu_mask(struct cpu_user_regs *regs,
                               unsigned long max_vcpus,
                               unsigned long *vcpu_mask)
{
    *vcpu_mask = GENMASK(max_vcpus - 1, 0);

    if ( regs->a0 )
    {
        struct trap_info utrap = {};
        unsigned int xlen = guest_xlen(regs);

        /* The guest's XLEN couldn't be determined (see guest_xlen()). */
        if ( !xlen )
        {
            domain_crash(current->domain,
                         "%s: couldn't determine the guest's XLEN\n",
                         __func__);
            return false;
        }

        *vcpu_mask = read_guest_ulong(regs->a0, xlen, &utrap);
        if ( utrap.scause )
        {
            utrap.sepc = regs->sepc;
            trap_redirect(&utrap);
            /*
             * trap_redirect() sets regs->sepc to the guest exception
             * vector. vsbi_handle_ecall() unconditionally adds 4 to sepc
             * after the handler returns, so compensate here to land at the
             * correct address.
             */
            regs->sepc -= 4;
            return false;
        }
    }

    return true;
}

static void cf_check hfence_ack(void *info) {}

static void vsbi_remote_hfence(struct cpu_user_regs *regs,
                               unsigned long max_vcpus,
                               struct riscv_hfence_entry *entry)
{
    struct domain *d = current->domain;
    unsigned long vcpu_mask;
    cpumask_t pcpu_mask = { };

    if ( !vsbi_get_vcpu_mask(regs, max_vcpus, &vcpu_mask) )
        return;

    for_each_set_bit ( i, vcpu_mask )
    {
        struct vcpu *rvcpu = domain_vcpu(d, i);

        if ( !rvcpu )
            continue;

        vcpu_hfence_enqueue(rvcpu, entry);

        if ( rvcpu != current && rvcpu->is_running )
            cpumask_set_cpu(rvcpu->processor, &pcpu_mask);
    }

    if ( !cpumask_empty(&pcpu_mask) )
    {
        local_irq_enable();
        on_selected_cpus(&pcpu_mask, hfence_ack, NULL, 1);
        local_irq_disable();
    }
}

static int vsbi_legacy_ecall_handler(unsigned long eid, unsigned long fid,
                                     struct cpu_user_regs *regs)
{
    int ret = 0;

    switch ( eid )
    {
    case SBI_EXT_0_1_CONSOLE_PUTCHAR:
        vsbi_print_char(regs->a0);
        break;

    case SBI_EXT_0_1_CONSOLE_GETCHAR:
        ret = SBI_ERR_NOT_SUPPORTED;
        break;

    case SBI_EXT_0_1_SET_TIMER:
        vtimer_set_timer(&current->arch.vtimer, regs->a0);
        regs->a0 = SBI_SUCCESS;
        break;

    case SBI_EXT_0_1_CLEAR_IPI:
        ret = vcpu_unset_interrupt(current, IRQ_VS_SOFT);
        break;

    case SBI_EXT_0_1_SEND_IPI:
    {
        struct domain *d = current->domain;
        unsigned long vcpu_mask;

        if ( !vsbi_get_vcpu_mask(regs, d->max_vcpus, &vcpu_mask) )
            break;

        for_each_set_bit ( i, vcpu_mask )
        {
            struct vcpu *rvcpu = domain_vcpu(d, i);

            if ( rvcpu && is_vcpu_online(rvcpu) )
            {
                ret = vcpu_set_interrupt(rvcpu, IRQ_VS_SOFT);
                if ( ret )
                    break;
            }
        }
        break;
    }

    case SBI_EXT_0_1_REMOTE_FENCE_I:
    {
        struct riscv_hfence_entry entry = {
            .type = RISCV_HFENCE_FENCE_I,
            .addr = regs->a1,
            .size = regs->a2,
        };

        vsbi_remote_hfence(regs, current->domain->max_vcpus, &entry);
        break;
    }

    case SBI_EXT_0_1_REMOTE_SFENCE_VMA:
    {
        struct riscv_hfence_entry entry = {
            .type = RISCV_HFENCE_VVMA,
            .addr = regs->a1,
            .size = regs->a2,
        };

        vsbi_remote_hfence(regs, current->domain->max_vcpus, &entry);
        break;
    }

    case SBI_EXT_0_1_REMOTE_SFENCE_VMA_ASID:
    {
        struct riscv_hfence_entry entry = {
            .type = RISCV_HFENCE_VVMA_ASID,
            .addr = regs->a1,
            .size = regs->a2,
            .asid = regs->a3,
        };

        vsbi_remote_hfence(regs, current->domain->max_vcpus, &entry);
        break;
    }

    default:
        /*
         * TODO: domain_crash() is acceptable here while things are still under
         * development.
         * It shouldn't stay like this in the end though: guests should not
         * be punished like this for something Xen hasn't implemented.
         */
        domain_crash(current->domain,
                     "%s: Unsupported legacy ecall: EID: #%#lx\n",
                     __func__, eid);
        break;
    }

    return ret;
}

VSBI_EXT(legacy, SBI_EXT_0_1_SET_TIMER, SBI_EXT_0_1_SHUTDOWN,
         vsbi_legacy_ecall_handler);
