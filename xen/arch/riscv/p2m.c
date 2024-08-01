#include <xen/bug.h>
#include <xen/domain_page.h>
#include <xen/event.h>
#include <xen/iommu.h>
#include <xen/lib.h>
#include <xen/mem_access.h>
#include <xen/rwlock.h>
#include <xen/sched.h>
#include <asm/domain.h>
#include <asm/p2m.h>

#define P2M_ROOT_LEVEL  (CONFIG_PAGING_LEVELS - 1)
#define P2M_ROOT_ORDER  (XEN_PT_LEVEL_ORDER(P2M_ROOT_LEVEL))
#define P2M_ROOT_PAGES  (1 << P2M_ROOT_ORDER)

#define GUEST_TABLE_MAP_FAILED 0
#define GUEST_TABLE_SUPER_PAGE 1
#define GUEST_TABLE_NORMAL_PAGE 2

/* Invalidate all possible Stage2 TLBs */
void __hfence_gvma_all(void);

/* Invalidate all possible Stage2 TLBs */
void __hfence_vvma_all(void);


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

mfn_t gfn_to_mfn(struct domain *d, gfn_t gfn)
{
    assert_failed("need to be implemented\n");

    return maddr_to_mfn(0);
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

static int p2m_remove_mapping(struct domain *d,
                       gfn_t start_gfn,
                       unsigned long nr,
                       mfn_t mfn);

int guest_physmap_remove_page(struct domain *d, gfn_t gfn, mfn_t mfn,
                              unsigned int page_order)
{
    return p2m_remove_mapping(d, gfn, (1 << page_order), mfn);
}

void vcpu_mark_events_pending(struct vcpu *v)
{
    WARN();
}

struct page_info *get_page_from_gfn(struct domain *d, unsigned long gfn,
                                    p2m_type_t *t, p2m_query_t q)
{
    assert_failed("need to be implemented\n");

    return 0;
}

/*
 * Force a synchronous P2M TLB flush.
 *
 * Must be called with the p2m lock held.
 */
static void p2m_force_tlb_flush_sync(struct p2m_domain *p2m)
{
    // p2m->need_flush = false;

    sfence_vma();
    __hfence_gvma_all();

    local_flush_icache_all();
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

    /*
     * "Trivial" initialisation is now complete.  Set the backpointer so
     * p2m_teardown() and friends know to do something.
     */
    p2m->domain = d;

    /*
     * Some IOMMUs don't support coherent PT walk. When the p2m is
     * shared with the CPU, Xen has to make sure that the PT changes have
     * reached the memory
     */
#ifdef CONFIG_HAS_PASSTHROUGH
    p2m->clean_pte = is_iommu_enabled(d) &&
        !iommu_has_feature(d, IOMMU_FEAT_COHERENT_WALK);
#else
    p2m->clean_pte = false;
#endif

    p2m->default_access = p2m_access_rwx;
    p2m->mem_access_enabled = false;
    radix_tree_init(&p2m->mem_access_settings);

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

/*
 * Find and map the root page table. The caller is responsible for
 * unmapping the table.
 *
 * The function will return NULL if the offset of the root table is
 * invalid.
 */
static pte_t *p2m_get_root_pointer(struct p2m_domain *p2m,
                                    gfn_t gfn)
{
    unsigned long root_table;

    /*
     * While the root table index is the offset from the previous level,
     * we can't use (P2M_ROOT_LEVEL - 1) because the root level might be
     * 0. Yet we still want to check if all the unused bits are zeroed.
     */
    root_table = gfn_x(gfn) >> (P2M_ROOT_ORDER +
                                PAGE_SHIFT);
    if ( root_table >= P2M_ROOT_PAGES )
        return NULL;

    return __map_domain_page(p2m->root + root_table);
}

/*
 * In the case of the P2M, the valid bit is used for other purpose. Use
 * the type to check whether an entry is valid.
 */
static inline bool p2m_is_valid(pte_t pte)
{
    return pte.p2m.type != p2m_invalid;
}

static inline bool p2m_is_mapping(pte_t pte, unsigned int level)
{
    return p2m_is_valid(pte) && pte_is_mapping(pte, level);
}

static void p2m_set_permission(pte_t *e, p2m_type_t t, p2m_access_t a)
{
    /* First apply type permissions */
    switch ( t )
    {
    case p2m_ram_rw:
        e->p2m.x = 0;
        e->p2m.w = 1;
        e->p2m.r = 1;
        break;

    case p2m_ram_ro:
        e->p2m.x = 0;
        e->p2m.w = 0;
        e->p2m.r = 1;
        break;
    case p2m_table:
        e->p2m.d = 0;
        e->p2m.u = 0;
        e->p2m.a = 0;
        return;

    default:
        BUG();
        break;
    }

    /* Then restrict with access permissions */
    switch ( a )
    {
    case p2m_access_rwx:
        e->p2m.x = e->p2m.r = e->p2m.w = 1;
        break;
    case p2m_access_wx:
        e->p2m.x = 1;
        e->p2m.r = 0;
        e->p2m.w = 1;
        break;
    case p2m_access_rw:
        e->p2m.x = 0;
        e->p2m.r = 1;
        e->p2m.w = 1;
        break;
    case p2m_access_w:
        e->p2m.x = 0;
        e->p2m.r = 0;
        e->p2m.w = 1;
        break;
    case p2m_access_rx:
    case p2m_access_rx2rw:
        e->p2m.x = 1;
        e->p2m.r = 1;
        e->p2m.w = 0;
        break;
    case p2m_access_x:
        e->p2m.x = 1;
        e->p2m.r = 0;
        e->p2m.w = 0;
        break;
    case p2m_access_r:
        e->p2m.x = 0;
        e->p2m.r = 1;
        e->p2m.w = 0;
        break;
    case p2m_access_n:
    case p2m_access_n2rwx:
        e->p2m.x = e->p2m.r = e->p2m.w = 0;
        break;
    }
}

static pte_t mfn_to_p2m_entry(mfn_t mfn, p2m_type_t t, p2m_access_t a)
{
    pte_t e = (pte_t) {
        .p2m.d = 1,
        .p2m.u = 1,
        .p2m.a = 1,
        .p2m.v = 1,
        .p2m.type = t,
    };

    BUILD_BUG_ON(p2m_table > (1 << 2));

    p2m_set_permission(&e, t, a);

    ASSERT(!(mfn_to_maddr(mfn) & ~PADDR_MASK));

    pte_set_mfn(e, mfn);

    return e;
}

/* Generate table entry with correct attributes. */
static pte_t page_to_p2m_table(struct page_info *page)
{
    return mfn_to_p2m_entry(page_to_mfn(page), p2m_table, p2m_access_rwx);
}

static inline void p2m_write_pte(pte_t *p, pte_t pte, bool clean_pte)
{
    write_pte(p, pte);
    if ( clean_pte )
    {
        printk("??? AAAA\n");
        clean_dcache(*p);
    }

    /* TODO: I am not sure that it is needed here... */
    sfence_vma();
    __hfence_gvma_all();

    flush_icache_all();
}

static struct page_info *p2m_alloc_page(struct domain *d)
{
    struct page_info *pg;

    /*
     * For hardware domain, there should be no limit in the number of pages that
     * can be allocated, so that the kernel may take advantage of the extended
     * regions. Hence, allocate p2m pages for hardware domains from heap.
     */
    if ( is_hardware_domain(d) )
    {
        pg = alloc_domheap_page(NULL, 0);
        if ( pg == NULL )
            printk(XENLOG_G_ERR "Failed to allocate P2M pages for hwdom.\n");
    }
    else
    {
        spin_lock(&d->arch.paging.lock);
        pg = page_list_remove_head(&d->arch.paging.p2m_freelist);
        spin_unlock(&d->arch.paging.lock);
    }

    return pg;
}

/* Allocate a new page table page and hook it in via the given entry. */
static int p2m_create_table(struct p2m_domain *p2m, pte_t *entry)
{
    struct page_info *page;
    pte_t *p;

    ASSERT(!p2m_is_valid(*entry));

    page = p2m_alloc_page(p2m->domain);
    if ( page == NULL )
        return -ENOMEM;

    page_list_add(page, &p2m->pages);

    p = __map_domain_page(page);
    clear_page(p);

    // if ( p2m->clean_pte )
        // clean_dcache_va_range(p, PAGE_SIZE);

    // sfence_vma();
    // __hfence_gvma_all();
    // __hfence_vvma_all();

    // flush_icache_all();


    unmap_domain_page(p);

    p2m_write_pte(entry, page_to_p2m_table(page), p2m->clean_pte);

    return 0;
}

/*
 * Take the currently mapped table, find the corresponding GFN entry,
 * and map the next table, if available. The previous table will be
 * unmapped if the next level was mapped (e.g GUEST_TABLE_NORMAL_PAGE
 * returned).
 *
 * The read_only parameters indicates whether intermediate tables should
 * be allocated when not present.
 *
 * Return values:
 *  GUEST_TABLE_MAP_FAILED: Either read_only was set and the entry
 *  was empty, or allocating a new page failed.
 *  GUEST_TABLE_NORMAL_PAGE: next level mapped normally
 *  GUEST_TABLE_SUPER_PAGE: The next entry points to a superpage.
 */
static int p2m_next_level(struct p2m_domain *p2m, bool read_only,
                          unsigned int level, pte_t **table,
                          unsigned int offset)
{
    pte_t *entry;
    int ret;
    mfn_t mfn;

    entry = *table + offset;

    if ( !p2m_is_valid(*entry) )
    {
        if ( read_only )
            return GUEST_TABLE_MAP_FAILED;

        ret = p2m_create_table(p2m, entry);
        if ( ret )
            return GUEST_TABLE_MAP_FAILED;
    }

    /* The function p2m_next_level is never called at the 0 level */
    ASSERT(level);
    if ( p2m_is_mapping(*entry, level) )
        return GUEST_TABLE_SUPER_PAGE;

    mfn = pte_get_mfn(*entry);

    unmap_domain_page(*table);
    *table = map_domain_page(mfn);

    return GUEST_TABLE_NORMAL_PAGE;
}

static int p2m_mem_access_radix_set(struct p2m_domain *p2m, gfn_t gfn,
                                    p2m_access_t a)
{
    int rc;

    if ( !p2m->mem_access_enabled )
        return 0;

    if ( p2m_access_rwx == a )
    {
        radix_tree_delete(&p2m->mem_access_settings, gfn_x(gfn));
        return 0;
    }

    rc = radix_tree_insert(&p2m->mem_access_settings, gfn_x(gfn),
                           radix_tree_int_to_ptr(a));
    if ( rc == -EEXIST )
    {
        /* If a setting already exists, change it to the new one */
        radix_tree_replace_slot(
            radix_tree_lookup_slot(
                &p2m->mem_access_settings, gfn_x(gfn)),
            radix_tree_int_to_ptr(a));
        rc = 0;
    }

    return rc;
}

/*
 * Lookup the MFN corresponding to a domain's GFN.
 * Lookup mem access in the ratrix tree.
 * The entries associated to the GFN is considered valid.
 */
static p2m_access_t p2m_mem_access_radix_get(struct p2m_domain *p2m, gfn_t gfn)
{
    void *ptr;

    if ( !p2m->mem_access_enabled )
        return p2m->default_access;

    ptr = radix_tree_lookup(&p2m->mem_access_settings, gfn_x(gfn));
    if ( !ptr )
        return p2m_access_rwx;
    else
        return radix_tree_ptr_to_int(ptr);
}

/*
 * Get the details of a given gfn.
 *
 * If the entry is present, the associated MFN will be returned and the
 * access and type filled up. The page_order will correspond to the
 * order of the mapping in the page table (i.e it could be a superpage).
 *
 * If the entry is not present, INVALID_MFN will be returned and the
 * page_order will be set according to the order of the invalid range.
 *
 * valid will contain the value of bit[0] (e.g valid bit) of the
 * entry.
 */
mfn_t p2m_get_entry(struct p2m_domain *p2m, gfn_t gfn,
                    p2m_type_t *t, p2m_access_t *a,
                    unsigned int *page_order,
                    bool *valid)
{
    paddr_t addr = gfn_to_gaddr(gfn);
    unsigned int level = 0;
    pte_t entry, *table;
    int rc;
    mfn_t mfn = INVALID_MFN;
    p2m_type_t _t;
    DECLARE_OFFSETS(offsets, addr);

    ASSERT(p2m_is_locked(p2m));

    /* Allow t to be NULL */
    t = t ?: &_t;

    *t = p2m_invalid;

    if ( valid )
        *valid = false;

    table = p2m_get_root_pointer(p2m, gfn);

    /*
     * the table should always be non-NULL because the gfn is below
     * p2m->max_mapped_gfn and the root table pages are always present.
     */
    if ( !table )
    {
        ASSERT_UNREACHABLE();
        level = P2M_ROOT_LEVEL;
        goto out;
    }

    for ( level = P2M_ROOT_LEVEL; level != 0; level-- )
    {
        rc = p2m_next_level(p2m, true, level, &table, offsets[level]);
        if ( rc == GUEST_TABLE_MAP_FAILED )
            goto out_unmap;
        else if ( rc != GUEST_TABLE_NORMAL_PAGE )
            break;
    }

    entry = table[offsets[level]];

    if ( p2m_is_valid(entry) )
    {
        *t = entry.p2m.type;

        if ( a )
            *a = p2m_mem_access_radix_get(p2m, gfn);

        mfn = pte_get_mfn(entry);
        /*
         * The entry may point to a superpage. Find the MFN associated
         * to the GFN.
         */
        mfn = mfn_add(mfn,
                      gfn_x(gfn) & ((1UL << XEN_PT_LEVEL_ORDER(level)) - 1));

        if ( valid )
            *valid = pte_is_valid(entry);
    }

out_unmap:
    unmap_domain_page(table);

out:
    if ( page_order )
        *page_order = XEN_PT_LEVEL_ORDER(level);

    return mfn;
}

mfn_t p2m_lookup(struct domain *d, gfn_t gfn, p2m_type_t *t)
{
    mfn_t mfn;
    struct p2m_domain *p2m = p2m_get_hostp2m(d);

    p2m_read_lock(p2m);
    mfn = p2m_get_entry(p2m, gfn, t, NULL, NULL, NULL);
    p2m_read_unlock(p2m);

    return mfn;
}

static inline void p2m_remove_pte(pte_t *p, bool clean_pte)
{
    pte_t pte;

    memset(&pte, 0x00, sizeof(pte));
    p2m_write_pte(p, pte, clean_pte);
}


/* Free lpae sub-tree behind an entry */
static void p2m_free_entry(struct p2m_domain *p2m,
                           pte_t entry, unsigned int level)
{
    p2m_remove_pte(&entry, p2m->clean_pte);
}

/*
 * Insert an entry in the p2m. This should be called with a mapping
 * equal to a page/superpage (4K, 2M, 1G).
 */
static int __p2m_set_entry(struct p2m_domain *p2m,
                           gfn_t sgfn,
                           unsigned int page_order,
                           mfn_t smfn,
                           p2m_type_t t,
                           p2m_access_t a)
{
    unsigned int level = 0;
    unsigned int target = 0; /* 3 - (page_order / XEN_PT_LPAE_SHIFT); */
    pte_t *table, *entry, orig_pte;
    int rc = 0;
    /* A mapping is removed if the MFN is invalid. */
    bool removing_mapping = mfn_eq(smfn, INVALID_MFN);
    DECLARE_OFFSETS(offsets, gfn_to_gaddr(sgfn));

    ASSERT(p2m_is_write_locked(p2m));

    /* Check if the level target is valid: we only support 4K */
    ASSERT(target == 0);

    table = p2m_get_root_pointer(p2m, sgfn);
    if ( !table )
        return -EINVAL;

    for ( level = P2M_ROOT_LEVEL; level != target; level-- )
    {
        /*
         * Don't try to allocate intermediate page table if the mapping
         * is about to be removed.
         */
        rc = p2m_next_level(p2m, removing_mapping,
                            level, &table, offsets[level]);
        if ( rc == GUEST_TABLE_MAP_FAILED )
        {
            /*
             * We are here because p2m_next_level has failed to map
             * the intermediate page table (e.g the table does not exist
             * and they p2m tree is read-only). It is a valid case
             * when removing a mapping as it may not exist in the
             * page table. In this case, just ignore it.
             */
            rc = removing_mapping ?  0 : -ENOENT;
            goto out;
        }
        else if ( rc != GUEST_TABLE_NORMAL_PAGE )
            break;
    }

    entry = table + offsets[level];

    /*
     * 1. For now we don't have support of superpages, so it is needed to
     *    be sure that current level is 0 ( 4K ).
     * 2. We should always be there with the correct level because
     *    all the intermediate tables have been installed if necessary.
     */
    ASSERT((level == 0) && (level == target));

    orig_pte = *entry;

    /*
     * The radix-tree can only work on 4KB. This is only used when
     * memaccess is enabled and during shutdown.
     */
    ASSERT(!p2m->mem_access_enabled || page_order == 0 ||
           p2m->domain->is_dying);
    /*
     * The access type should always be p2m_access_rwx when the mapping
     * is removed.
     */
    ASSERT(!mfn_eq(INVALID_MFN, smfn) || (a == p2m_access_rwx));
    /*
     * Update the mem access permission before update the P2M. So we
     * don't have to revert the mapping if it has failed.
     */
    rc = p2m_mem_access_radix_set(p2m, sgfn, a);
    if ( rc )
        goto out;

    if ( pte_is_valid(orig_pte) || removing_mapping )
        p2m_remove_pte(entry, p2m->clean_pte);

    if ( !removing_mapping )
        /* Flush can be deferred if the entry is removed */
        // p2m->need_flush |= !!pte_is_valid(orig_pte);
    // else
    {
        pte_t pte = mfn_to_p2m_entry(smfn, t, a);

        /* Superpage entry isn't supported yet */
        ASSERT(level == 0);

        /*
         * It is necessary to flush the TLB before writing the new entry
         * to keep coherency when the previous entry was valid.
         *
         * Although, it could be defered when only the permissions are
         * changed (e.g in case of memaccess).
         */
        // if ( pte_is_valid(orig_pte) )
        // {
        //     if ( likely(!p2m->mem_access_enabled) ||
                //  P2M_CLEAR_PERM(pte) != P2M_CLEAR_PERM(orig_pte) )
                p2m_force_tlb_flush_sync(p2m);
        //     else
        //         p2m->need_flush = true;
        // }

        p2m_write_pte(entry, pte, p2m->clean_pte);

        // p2m->max_mapped_gfn = gfn_max(p2m->max_mapped_gfn,
        //                               gfn_add(sgfn, (1UL << page_order) - 1));
        // p2m->lowest_mapped_gfn = gfn_min(p2m->lowest_mapped_gfn, sgfn);
    }

#ifdef CONFIG_HAS_PASSTHROUGH
    if ( is_iommu_enabled(p2m->domain) &&
         (pte_is_valid(orig_pte) || pte_is_valid(*entry)) )
    {
        unsigned int flush_flags = 0;

        if ( pte_is_valid(orig_pte) )
            flush_flags |= IOMMU_FLUSHF_modified;
        if ( pte_is_valid(*entry) )
            flush_flags |= IOMMU_FLUSHF_added;

        rc = iommu_iotlb_flush(p2m->domain, _dfn(gfn_x(sgfn)),
                               1UL << page_order, flush_flags);
    }
    else
#endif
        rc = 0;

    /*
     * Free the entry only if the original pte was valid and the base
     * is different (to avoid freeing when permission is changed).
     */
    if ( p2m_is_valid(orig_pte) &&
         !mfn_eq(pte_get_mfn(*entry), pte_get_mfn(orig_pte)) )
        p2m_free_entry(p2m, orig_pte, level);

out:
    unmap_domain_page(table);

    return rc;
}

int p2m_set_entry(struct p2m_domain *p2m,
                  gfn_t sgfn,
                  unsigned long nr,
                  mfn_t smfn,
                  p2m_type_t t,
                  p2m_access_t a)
{
    int rc = 0;

    /*
     * Any reference taken by the P2M mappings (e.g. foreign mapping) will
     * be dropped in relinquish_p2m_mapping(). As the P2M will still
     * be accessible after, we need to prevent mapping to be added when the
     * domain is dying.
     */
    if ( unlikely(p2m->domain->is_dying) )
        return -ENOMEM;

    while ( nr )
    {
        unsigned long mask;
        unsigned long order;

        /*
         * Don't take into account the MFN when removing mapping (i.e
         * MFN_INVALID) to calculate the correct target order.
         *
         * XXX: Support superpage mappings if nr is not aligned to a
         * superpage size.
         */
        mask = !mfn_eq(smfn, INVALID_MFN) ? mfn_x(smfn) : 0;
        mask |= gfn_x(sgfn) | nr;

        /* Always map 4k by 4k when memaccess is enabled */
        /* Only 4k is supported for now */
        /*
        if ( unlikely(p2m->mem_access_enabled) )
            order = XEN_PT_LEVEL_ORDER(0);
        else if ( !(mask & ((1UL << XEN_PT_LEVEL_ORDER(1)) - 1)) )
            order = XEN_PT_LEVEL_ORDER(1);
        else if ( !(mask & ((1UL << XEN_PT_LEVEL_ORDER(2)) - 1)) )
            order = XEN_PT_LEVEL_ORDER(2);
        else
        */
            order = XEN_PT_LEVEL_ORDER(0);

        rc = __p2m_set_entry(p2m, sgfn, order, smfn, t, a);
        if ( rc )
            break;

        sgfn = gfn_add(sgfn, (1 << order));
        if ( !mfn_eq(smfn, INVALID_MFN) )
           smfn = mfn_add(smfn, (1 << order));

        nr -= (1 << order);
    }

    return rc;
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

// __attribute__((optimize("O0")))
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

        // if ( !mfn_valid(mfn) )
        // {
        //     printk("!mfn_valid(0x%lx) frametable_base_pdx(%lx)\n", pfn_to_pdx(mfn.mfn), frametable_base_pdx);
        //     // printk("frametable_base_pdx(0x%lx)\n", frametable)
        // }

        if ( !mfn_eq(mfn_add(mfn, i), mfn_return) )
            printk("!mfn_eq(mfn_add(0x%lx, %lx), 0x%lx))\n", mfn.mfn, i, mfn_return.mfn);

        // printk("p2m_type_t(%d)\n", t);


        // if ( /* p2m_is_any_ram(t) && */
        //      (!mfn_valid(mfn) || !mfn_eq(mfn_add(mfn, i), mfn_return)) )
        // {
        //     rc = -EILSEQ;
        //     goto out;
        // }

        i += (1UL << cur_order) -
             ((gfn_x(start_gfn) + i) & ((1UL << cur_order) - 1));
    }

    rc = p2m_set_entry(p2m, start_gfn, nr, INVALID_MFN,
                       p2m_invalid, p2m_access_rwx);

// out:
    p2m_write_unlock(p2m);

    return rc;
}

int guest_physmap_add_entry(struct domain *d,
                            gfn_t gfn,
                            mfn_t mfn,
                            unsigned long page_order,
                            p2m_type_t t)
{
    return p2m_insert_mapping(d, gfn, (1 << page_order), mfn, t);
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

    // if ( ( n->arch.vsfile_pcpu != cpu_physical_id(n->processor) ) && n->arch.vgic->map_iomem )
    //     n->arch.vgic->map_iomem(n);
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

