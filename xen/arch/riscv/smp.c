#include <xen/bug.h>
#include <xen/cpumask.h>
#include <xen/lib.h>

#include <asm/processor.h>
#include <asm/sbi.h>

/* tp points to one of these per cpu */
struct pcpu_info pcpu_info[NR_CPUS];

void arch_flush_tlb_mask(const cpumask_t *mask)
{
    struct cpumask tmask;
    unsigned long *hart_mask;

    /* Flush G-stage TLB on the local hart */
    asm volatile ("hfence.gvma" ::: "memory");

    /* Flush G-stage TLB on remote harts via SBI */
    sbi_cpumask_to_hartmask(mask, &tmask);
    hart_mask = cpumask_bits(&tmask);
    sbi_remote_hfence_gvma(hart_mask, 0, 0);
}

/*
 * The utilization of the printk() function within this function has
 * the potential to result in a deadlock.
 */
void smp_send_event_check_mask(const cpumask_t *mask)
{
    struct cpumask tmask;
    unsigned long *hart_mask;

    sbi_cpumask_to_hartmask(mask, &tmask);
    hart_mask = cpumask_bits(&tmask);

    sbi_send_ipi(hart_mask);
}

void smp_send_call_function_mask(const cpumask_t *mask)
{
}

/*
 * Local variables:
 * mode: C
 * c-file-style: "BSD"
 * c-basic-offset: 4
 * indent-tabs-mode: nil
 * End:
 */
