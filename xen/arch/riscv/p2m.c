#include <xen/bug.h>
#include <xen/domain_page.h>
#include <xen/event.h>
#include <xen/lib.h>
#include <xen/rwlock.h>
#include <xen/sched.h>
#include <asm/domain.h>
#include <asm/p2m.h>

static inline int p2m_remove_mapping(struct domain *d,
                                     gfn_t start_gfn,
                                     unsigned long nr,
                                     mfn_t mfn)
{
    struct p2m_domain *p2m = p2m_get_hostp2m(d);
    unsigned long i;
    int rc;

    p2m_write_lock(p2m);
    /*
     * Before removing the GFN - MFN mapping for any RAM pages make sure
     * that there is no difference between what is already mapped and what
     * is requested to be unmapped.
     * If they don't match bail out early. For instance, this could happen
     * if two CPUs are requesting to unmap the same P2M entry concurrently.
     */
    for ( i = 0; i < nr; )
    {
        unsigned int cur_order;
        p2m_type_t t;
        mfn_t mfn_return = p2m_get_entry(p2m, gfn_add(start_gfn, i), &t, NULL,
                                         &cur_order, NULL);

        if ( p2m_is_any_ram(t) &&
             (!mfn_valid(mfn) || !mfn_eq(mfn_add(mfn, i), mfn_return)) )
        {
            rc = -EILSEQ;
            goto out;
        }

        i += (1UL << cur_order) -
             ((gfn_x(start_gfn) + i) & ((1UL << cur_order) - 1));
    }

    rc = p2m_set_entry(p2m, start_gfn, nr, INVALID_MFN,
                       p2m_invalid, p2m_access_rwx);

out:
    p2m_write_unlock(p2m);

    return rc;
}

/* Return the size of the pool, in bytes. */
int arch_get_paging_mempool_size(struct domain *d, uint64_t *size)
{
    assert_failed("need to be implemented\n");

    return 0;
}

int arch_set_paging_mempool_size(struct domain *d, uint64_t size)
{
    assert_failed("need to be implemented\n");

    return 0;
}

void memory_type_changed(struct domain *d)
{
}

unsigned long p2m_pod_decrease_reservation(struct domain *d, gfn_t gfn,
                                           unsigned int order)
{
    return 0;
}

int guest_physmap_mark_populate_on_demand(struct domain *d,
                                          unsigned long gfn,
                                          unsigned int order)
{
    assert_failed("need to be implemented\n");

    return 0;
}

mfn_t gfn_to_mfn(struct domain *d, gfn_t gfn)
{
    return p2m_lookup(d, gfn, NULL);
}

int map_mmio_regions(struct domain *d,
                     gfn_t start_gfn,
                     unsigned long nr,
                     mfn_t mfn)
{
    assert_failed("need to be implemented\n");

    return -1;
}

int unmap_mmio_regions(struct domain *d,
                       gfn_t start_gfn,
                       unsigned long nr,
                       mfn_t mfn)
{
    assert_failed("need to be implemented\n");

    return -1;
}

int guest_physmap_remove_page(struct domain *d, gfn_t gfn, mfn_t mfn,
                              unsigned int page_order)
{
    return p2m_remove_mapping(d, gfn, (1 << page_order), mfn);
}

struct page_info *get_page_from_gfn(struct domain *d, unsigned long gfn,
                                    p2m_type_t *t, p2m_query_t q)
{
    // struct page_info *page;

    /*
     * Special case for DOMID_XEN as it is the only domain so far that is
     * not auto-translated.
     */
    if ( likely(d != dom_xen) ){
        return p2m_get_page_from_gfn(d, _gfn(gfn), t);
    }

    /* Non-translated guests see 1-1 RAM / MMIO mappings everywhere */
    //
    // if ( t )
    //     *t = p2m_invalid;
    //
    // page = mfn_to_page(_mfn(gfn));
    //
    // if ( !mfn_valid(_mfn(gfn)) || !get_page(page, d) )
    //     return NULL;
    //
    // if ( t )
    //     *t = likely(d != dom_io) ? p2m_ram_rw : p2m_mmio_direct_io;

    printk("toto\n");
    return NULL;
}


/*
 * Force a synchronous P2M TLB flush.
 *
 * Must be called with the p2m lock held.
 */
static void p2m_force_tlb_flush_sync(struct p2m_domain *p2m)
{
    asm volatile ("sfence.vma");
}

void clear_and_clean_page(struct page_info *page)
{
    void *p = __map_domain_page(page);

    clear_page(p);
    unmap_domain_page(p);
}

static struct page_info *p2m_get_clean_page(struct domain *d)
{
    struct page_info *page;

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

    ppn = (page_to_maddr(page_info) >> PAGE_SHIFT) & HGATP_PPN;

    /* ASID not supported yet */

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

    p2m->default_access = p2m_access_rwx;
    p2m->domain = d;

    return 0;
}

struct page_info *p2m_get_page_from_gfn(struct domain *d, gfn_t gfn,
                                        p2m_type_t *t)
{
    p2m_type_t p2mt = {0};
    struct page_info *page;

    mfn_t mfn = p2m_lookup(d, gfn, &p2mt);

    if ( t )
        *t = p2mt;

    if ( !mfn_valid(mfn) )
        return NULL;

    page = mfn_to_page(mfn);

    return get_page(page, d) ? page : NULL;
}

static paddr_t get_p2m_root_pt_mfn(struct p2m_domain *p2m)
{
    return (p2m->hgatp & HGATP_PPN) << PAGE_SHIFT;
}

static vaddr_t p2m_get_root_pointer(struct p2m_domain *p2m)
{
    return (vaddr_t)map_domain_page(maddr_to_mfn(get_p2m_root_pt_mfn(p2m)));
}

mfn_t p2m_lookup(struct domain *d, gfn_t gfn, p2m_type_t *t)
{
    struct p2m_domain *p2m = p2m_get_hostp2m(d);
    p2m_type_t _t;
    mfn_t mfn;

    p2m_read_lock(p2m);
    mfn = p2m_get_entry(p2m, gfn, &_t, NULL, NULL, NULL);
    p2m_read_unlock(p2m);

    if ( t )
        *t = _t;

    return mfn;
}

int set_foreign_p2m_entry(struct domain *d, const struct domain *fd,
                          unsigned long gfn, mfn_t mfn)
{
    struct page_info *page = mfn_to_page(mfn);
    int rc;

    ASSERT(arch_acquire_resource_check(d));

    if ( !get_page(page, fd) )
        return -EINVAL;

    /*
     * It is valid to always use p2m_map_foreign_rw here as if this gets
     * called then d != fd. A case when d == fd would be rejected by
     * rcu_lock_remote_domain_by_id() earlier. Put a respective ASSERT()
     * to catch incorrect usage in future.
     */
    ASSERT(d != fd);

    rc = guest_physmap_add_entry(d, _gfn(gfn), mfn, 0, p2m_map_foreign_rw);
    if ( rc )
        put_page(page);

    return rc;
}

int guest_physmap_add_entry(struct domain *d,
                            gfn_t gfn,
                            mfn_t mfn,
                            unsigned long page_order,
                            p2m_type_t t)
{
    const unsigned long nr = 1 << page_order;
    paddr_t guest_start, guest_end;
    vaddr_t root;
    unsigned long i = 0;

    // printk("%s: map %lu pages from gfn 0x%02lx to mfn 0x%02lx\n", __func__,
    //         nr, gfn_to_gaddr(gfn), mfn_to_maddr(mfn));

    root = p2m_get_root_pointer(p2m_get_hostp2m(d));
    guest_start = gfn_to_gaddr(gfn);
    guest_end = guest_start + (nr * PAGE_SIZE);

    for (i = 0; i < nr; i++ )
    {
        paddr_t guest_addr = guest_start + (i * PAGE_SIZE);
        paddr_t supervisor_addr = mfn_to_maddr(mfn) + (i * PAGE_SIZE);
        pt_update(root, guest_addr, supervisor_addr, false,
                  d, PTE_READABLE | PTE_WRITABLE | PTE_EXECUTABLE | PTE_USER | PTE_DIRTY | PTE_ACCESSED);

        /* Remove this after pt_update/pt_walk stand the test of time */
        BUG_ON(pt_walk(root, guest_addr, false) != supervisor_addr);

    }
    unmap_domain_page(root);

    return 0;
}

void p2m_save_state(struct vcpu *p)
{
}

void p2m_restore_state(struct vcpu *n)
{
    struct p2m_domain *p2m = p2m_get_hostp2m(n->domain);

    if ( is_idle_vcpu(n) )
    {
        printk("%s: is_idle_vcpu\n", __func__);
        return;
    }

    n->arch.hgatp = p2m->hgatp;
}

/*
 * Set the pool of pages to the required number of pages.
 * Returns 0 for success, non-zero for failure.
 * Call with d->arch.paging.lock held.
 */
int p2m_set_allocation(struct domain *d, unsigned long pages, bool *preempted)
{
    struct page_info *pg;

    ASSERT(spin_is_locked(&d->arch.paging.lock));

    for ( ; ; )
    {
        if ( d->arch.paging.p2m_total_pages < pages )
        {
            /* Need to allocate more memory from domheap */
            pg = alloc_domheap_page(NULL, 0);
            if ( pg == NULL )
            {
                printk(XENLOG_ERR "Failed to allocate P2M pages.\n");
                return -ENOMEM;
            }
            ACCESS_ONCE(d->arch.paging.p2m_total_pages) =
                d->arch.paging.p2m_total_pages + 1;
            page_list_add_tail(pg, &d->arch.paging.p2m_freelist);
        }
        else if ( d->arch.paging.p2m_total_pages > pages )
        {
            /* Need to return memory to domheap */
            pg = page_list_remove_head(&d->arch.paging.p2m_freelist);
            if( pg )
            {
                ACCESS_ONCE(d->arch.paging.p2m_total_pages) =
                    d->arch.paging.p2m_total_pages - 1;
                free_domheap_page(pg);
            }
            else
            {
                printk(XENLOG_ERR
                       "Failed to free P2M pages, P2M freelist is empty.\n");
                return -ENOMEM;
            }
        }
        else
            break;

        /* Check to see if we need to yield and try again */
        if ( preempted && general_preempt_check() )
        {
            *preempted = true;
            return -ERESTART;
        }
    }

    return 0;
}

int p2m_teardown_allocation(struct domain *d)
{
    int ret = 0;
    bool preempted = false;

    spin_lock(&d->arch.paging.lock);
    if ( d->arch.paging.p2m_total_pages != 0 )
    {
        ret = p2m_set_allocation(d, 0, &preempted);
        if ( preempted )
        {
            spin_unlock(&d->arch.paging.lock);
            return -ERESTART;
        }
        ASSERT(d->arch.paging.p2m_total_pages == 0);
    }
    spin_unlock(&d->arch.paging.lock);

    return ret;
}

static unsigned long p2m_type_to_flags(p2m_type_t t)
{
    switch ( t )
    {
    case p2m_ram_rw:
        return PTE_READABLE | PTE_WRITABLE | PTE_EXECUTABLE |
               PTE_USER | PTE_DIRTY | PTE_ACCESSED;

    case p2m_ram_ro:
        return PTE_READABLE | PTE_EXECUTABLE |
               PTE_USER | PTE_ACCESSED;

    case p2m_invalid:
    default:
        return 0;
    }
}

static p2m_type_t pt_to_p2m_type(pt_t pt)
{
    if ( !pt.v || !pt.r )
        return p2m_invalid;

    if ( pt.w )
        return p2m_ram_rw;

    return p2m_ram_ro;
}

static unsigned long p2m_access_to_flags(p2m_access_t a, unsigned long flags)
{
    switch ( a )
    {
    case p2m_access_rwx:
        break; /* No restriction */
    case p2m_access_rw:
        flags &= ~PTE_EXECUTABLE;
        break;
    case p2m_access_rx:
        flags &= ~PTE_WRITABLE;
        break;
    case p2m_access_r:
        flags &= ~(PTE_WRITABLE | PTE_EXECUTABLE);
        break;
    case p2m_access_wx:
        flags &= ~PTE_READABLE;
        break;
    case p2m_access_x:
        flags &= ~(PTE_READABLE | PTE_WRITABLE);
        break;
    case p2m_access_n:
        flags = 0;
        break;
    default:
        break;
    }

    return flags;
}
int p2m_insert_mapping(struct domain *d, gfn_t start_gfn, unsigned long nr,
                       mfn_t mfn, p2m_type_t t)
{
    struct p2m_domain *p2m = p2m_get_hostp2m(d);
    int rc;

    p2m_write_lock(p2m);
    rc = p2m_set_entry(p2m, start_gfn, nr, mfn, t, p2m->default_access);
    p2m_write_unlock(p2m);

    return rc;
}

mfn_t p2m_get_entry(struct p2m_domain *p2m, gfn_t gfn,
                    p2m_type_t *t, p2m_access_t *a,
                    unsigned int *page_order,
                    bool *valid)
{
    paddr_t gaddr = gfn_to_gaddr(gfn);
    pte_t *pte;
    unsigned int index, level;
    int j;
    mfn_t mfn = INVALID_MFN;
    p2m_type_t _t;
    vaddr_t root;

    ASSERT(p2m_is_locked(p2m));

    /* Allow t to be NULL */
    t = t ?: &_t;
    *t = p2m_invalid;

    if ( valid )
        *valid = false;

    root = p2m_get_root_pointer(p2m);
    if ( !root )
    {
        ASSERT_UNREACHABLE();
        level = P2M_ROOT_LEVEL;
        goto out;
    }

    for ( level = P2M_ROOT_LEVEL, pte = (pte_t *)root; level > 0; level-- )
    {
        index = pt_index(level, gaddr);

        if ( !pte_is_valid(pte[index]) || !pte_is_table(pte[index], level) )
            goto out_unmap;

        pte = map_domain_table(&pte[index]);
    }

    /* Level 0 — leaf 4K */
    ASSERT(level == 0);
    index = pt_index(level, gaddr);

    if ( pte_is_valid(pte[index]) )
    {
        *t = pt_to_p2m_type(pte[index].bits);
        mfn = maddr_to_mfn(pte_to_paddr(pte[index]));

        if ( a )
            *a = p2m->default_access;
        if ( valid )
            *valid = true;
    }

out_unmap:
    j = P2M_ROOT_LEVEL;
    for ( pte = (pte_t *)root; j >= (int)level; j-- )
    {
        unmap_domain_page(pte);
        index = pt_index(j, gaddr);
        pte = &pte[index];
    }

out:
    if ( page_order )
        *page_order = XEN_PT_LEVEL_ORDER(level);

    return mfn;
}

/*
* TODO: Support superpage mappings. Currently all mappings are done 4k by 4k,
* which is functional but inefficient for large regions. ARM uses FIRST_ORDER
* (1GB) and SECOND_ORDER (2MB) superpages when alignment allows it.
*/
int p2m_set_entry(struct p2m_domain *p2m,
            gfn_t sgfn,
            unsigned long nr,
            mfn_t smfn,
            p2m_type_t t,
            p2m_access_t a)
{
    unsigned long i;
    vaddr_t root;
    int rc = 0;

    // printk("%s: map %lu pages from gfn 0x%02lx to mfn 0x%02lx\n", __func__,
    //         nr, gfn_to_gaddr(sgfn), mfn_to_maddr(smfn));

    if ( unlikely(p2m->domain->is_dying) )
        return -ENOMEM;

    root = p2m_get_root_pointer(p2m);

    for ( i = 0; i < nr; i++ )
    {
        paddr_t ga = gfn_to_gaddr(gfn_add(sgfn, i));
        paddr_t ma = mfn_eq(smfn, INVALID_MFN)
                    ? 0
                    : mfn_to_maddr(mfn_add(smfn, i));
        unsigned long flags = mfn_eq(smfn, INVALID_MFN)
                    ? 0
                    : p2m_access_to_flags(a, p2m_type_to_flags(t));

        rc = pt_update(root, ga, ma, false, p2m->domain, flags);
        if ( rc )
            break;

        /* Remove this after pt_update/pt_walk stand the test of time */
        BUG_ON(pt_walk(root, ga, false) != ma);
    }

    unmap_domain_page(root);
    return rc;
}

unsigned int p2m_get_gpaddr_bits(const struct domain *d)
{
#ifdef CONFIG_RISCV_64
    unsigned long mode = (d->arch.p2m.hgatp & HGATP64_MODE_MASK) >> HGATP_MODE_SHIFT;
#else
#error "p2m_get_gpaddr_bits not supported on rv32"
#endif
    switch ( mode )
    {
    case HGATP_MODE_SV32X4: return 34;
    case HGATP_MODE_SV39X4: return 41;
    case HGATP_MODE_SV48X4: return 50;
    case HGATP_MODE_SV57X4: return 59;
    default:
        ASSERT_UNREACHABLE();
        return 0;
    }
}
