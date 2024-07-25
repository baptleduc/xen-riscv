#ifndef __ASM_RISCV_FLUSHTLB_H__
#define __ASM_RISCV_FLUSHTLB_H__

#include <xen/cpumask.h>
#include <public/domctl.h>

static inline void local_flush_icache_all(void)
{
	asm volatile ("fence.i" ::: "memory");
}

static inline void flush_icache_all(void)
{
	local_flush_icache_all();

    if ( num_online_cpus() > 1 )
        sbi_remote_fence_i(NULL);
}

/* Flush TLB of local processor for address va. */
static inline void flush_xen_tlb_one_local(vaddr_t va)
{
    asm volatile ( "sfence.vma %0" :: "r" (va) : "memory" );
}

/*
 * Flush a range of VA's hypervisor mappings from the TLB of the local
 * processor.
 */
static inline void flush_xen_tlb_range_va_local(vaddr_t va,
                                                unsigned long size)
{
    vaddr_t end = va + size;

    RISCV_FENCE(rw, rw);

    while ( va < end )
    {
        flush_xen_tlb_one_local(va);
        va += PAGE_SIZE;
    }
    RISCV_FENCE(rw, rw);

    flush_icache_all();
}

/*
 * Filter the given set of CPUs, removing those that definitely flushed their
 * TLB since @page_timestamp.
 */
/* XXX lazy implementation just doesn't clear anything.... */
static inline void tlbflush_filter(cpumask_t *mask, uint32_t page_timestamp) {}

#define tlbflush_current_time() (0)

static inline void page_set_tlbflush_timestamp(struct page_info *page)
{
    BUG();
}

/* Flush specified CPUs' TLBs */
void arch_flush_tlb_mask(const cpumask_t *mask);

#endif /* __ASM_RISCV_FLUSHTLB_H__ */
/*
 * Local variables:
 * mode: C
 * c-file-style: "BSD"
 * c-basic-offset: 4
 * indent-tabs-mode: nil
 * End:
 */
