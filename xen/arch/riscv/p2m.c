#include <xen/domain_page.h>
#include <xen/mm.h>
#include <xen/pfn.h>
#include <xen/rwlock.h>
#include <xen/sched.h>
#include <xen/spinlock.h>

#include <asm/page.h>
#include <asm/p2m.h>

/*
 * Set to the maximum configured support for IPA bits, so the number of IPA bits can be
 * restricted by external entity (e.g. IOMMU).
 */
unsigned int __read_mostly p2m_ipa_bits = PADDR_BITS;

/*
 * Force a synchronous P2M TLB flush.
 *
 * Must be called with the p2m lock held.
 */
static void p2m_force_tlb_flush_sync(struct p2m_domain *p2m)
{
    ASSERT(p2m_is_write_locked(p2m));

#if defined(__riscv_hh) || defined(__riscv_h)
    asm volatile ( "hfence.gvma" ::: "memory" );
#else
    asm volatile ( ".insn r 0x73, 0x0, 0x31, x0, x0, x0" ::: "memory" );
#endif

    p2m->need_flush = false;
}

static void p2m_tlb_flush_sync(struct p2m_domain *p2m)
{
    if ( p2m->need_flush )
        p2m_force_tlb_flush_sync(p2m);
}

/* Unlock the flush and do a P2M TLB flush if necessary */
void p2m_write_unlock(struct p2m_domain *p2m)
{
    /*
     * The final flush is done with the P2M write lock taken to avoid
     * someone else modifying the P2M wbefore the TLB invalidation has
     * completed.
     */
    p2m_tlb_flush_sync(p2m);

    write_unlock(&p2m->lock);
}

static void clear_and_clean_page(struct page_info *page)
{
    void *p = __map_domain_page(page);

    clear_page(p);
    unmap_domain_page(p);
}

static struct page_info *p2m_get_clean_page(struct domain *d)
{
    struct page_info *page;

    /*
     * As mentioned in the Priviliged Architecture Spec (version 20240411)
     * As explained in Section 18.5.1, for the paged virtual-memory schemes
     * (Sv32x4, Sv39x4, Sv48x4, and Sv57x4), the root page table is 16 KiB
     * and must be aligned to a 16-KiB boundary.
     */
    page = alloc_domheap_pages(NULL, 2, 0);
    if ( page == NULL )
        return NULL;

    clear_and_clean_page(page);

    return page;
}

static struct page_info *p2m_allocate_root(struct domain *d)
{
    return p2m_get_clean_page(d);
}

static unsigned long hgatp_from_page_info(struct page_info *page_info)
{
    unsigned long ppn;
    unsigned long hgatp_mode;

    ppn = PFN_DOWN(page_to_maddr(page_info)) & HGATP_PPN;

    /* ASID (VMID) not supported yet */

#if RV_STAGE1_MODE == SATP_MODE_SV39
    hgatp_mode = HGATP_MODE_SV39X4;
#elif RV_STAGE1_MODE == SATP_MODE_SV48
    hgatp_mode = HGATP_MODE_SV48X4;
#else
    #error "add HGATP_MODE"
#endif

    return ppn | (hgatp_mode << HGATP_MODE_SHIFT);
}

static int p2m_alloc_table(struct domain *d)
{
    struct p2m_domain *p2m = p2m_get_hostp2m(d);

    p2m->root = p2m_allocate_root(d);
    if ( !p2m->root )
        return -ENOMEM;

    p2m->hgatp = hgatp_from_page_info(p2m->root);

    /*
     * Make sure that all TLBs corresponding to the new VMID are flushed
     * before using it
     */
    p2m_write_lock(p2m);
    p2m_force_tlb_flush_sync(p2m);
    p2m_write_unlock(p2m);

    return 0;
}

int p2m_init(struct domain *d)
{
    struct p2m_domain *p2m = p2m_get_hostp2m(d);
    int rc;

    rc = p2m_alloc_table(d);
    if ( rc )
        return rc;

    rwlock_init(&p2m->lock);
    spin_lock_init(&d->arch.paging.lock);
    INIT_PAGE_LIST_HEAD(&p2m->pages);
    INIT_PAGE_LIST_HEAD(&d->arch.paging.p2m_freelist);

    return 0;
}

int p2m_set_allocation(struct domain *d, unsigned long pages, bool *preempted)
{
    BUG_ON("unimplemented\n");
    return -EINVAL;
}

int map_regions_p2mt(struct domain *d,
                     gfn_t gfn,
                     unsigned long nr,
                     mfn_t mfn,
                     p2m_type_t p2mt)
{
    BUG_ON("unimplemented\n");
    return -EINVAL;
    // return p2m_insert_mapping(d, gfn, nr, mfn, p2mt);
}
