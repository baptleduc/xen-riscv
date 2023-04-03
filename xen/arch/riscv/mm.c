#include <xen/compiler.h>
#include <xen/init.h>
#include <xen/kernel.h>
#include <xen/lib.h>
#include <xen/libfdt/libfdt.h>
#include <xen/mm.h>
#include <xen/page-size.h>
#include <asm/early_printk.h>

#include <asm/early_printk.h>
#include <asm/config.h>
#include <asm/csr.h>
#include <asm/page.h>
#include <asm/processor.h>

struct mmu_desc {
    unsigned long num_levels;
    unsigned int pgtbl_count;
    pte_t *next_pgtbl;
    pte_t *pgtbl_base;
} mmu_desc = { 0, 0, NULL, 0 };

extern unsigned char cpu0_boot_stack[STACK_SIZE];
extern unsigned long boot_phys_offset;
extern unsigned long boot_cpu_id;

#define PHYS_OFFSET ((unsigned long)_start - XEN_VIRT_START)
#define LOAD_TO_LINK(addr) ((addr) - PHYS_OFFSET)
#define LINK_TO_LOAD(addr) ((addr) + PHYS_OFFSET)


/*
 * It is expected that Xen won't be more then 2 MB.
 * The check in xen.lds.S guarantees that.
 * At least 4 page (in case when Sv48 or Sv57 are used )
 * tables are needed to cover 2 MB. One for each page level
 * table with PAGE_SIZE = 4 Kb
 *
 * One L0 page table can cover 2 MB
 * (512 entries of one page table * PAGE_SIZE).
 *
 * It might be needed one more page table in case when
 * Xen load address isn't 2 MB aligned.
 *
 */
#define PGTBL_INITIAL_COUNT     (5)

#define PGTBL_ENTRY_AMOUNT  (PAGE_SIZE / sizeof(pte_t))

/* Limits of frametable */
// unsigned long frametable_virt_end __read_mostly;
unsigned long frametable_base_pdx;

unsigned long max_page;

/* Limits of the Xen heap */
mfn_t xenheap_mfn_start __read_mostly = INVALID_MFN_INITIALIZER;
mfn_t xenheap_mfn_end __read_mostly;
vaddr_t xenheap_virt_end __read_mostly;
vaddr_t xenheap_virt_start __read_mostly;
unsigned long xenheap_base_pdx __read_mostly;

pte_t __section(".bss.page_aligned") __aligned(PAGE_SIZE)
stage1_pgtbl_root[PGTBL_ENTRY_AMOUNT];

pte_t __section(".bss.page_aligned") __aligned(PAGE_SIZE)
stage1_pgtbl_nonroot[PGTBL_INITIAL_COUNT * PGTBL_ENTRY_AMOUNT];

#define HANDLE_PGTBL(curr_lvl_num)                                          \
    index = pt_index(curr_lvl_num, page_addr);                              \
    if ( pte_is_valid(pgtbl[index]) )                                       \
    {                                                                       \
        /* Find L{ 0-3 } table */                                           \
        pgtbl = (pte_t *)pte_to_paddr(pgtbl[index]);                        \
    }                                                                       \
    else                                                                    \
    {                                                                       \
        /* Allocate new L{0-3} page table */                                \
        if ( mmu_desc->pgtbl_count == PGTBL_INITIAL_COUNT )                 \
        {                                                                   \
            early_printk("(XEN) No initial table available\n");             \
            /* panic(), BUG() or ASSERT() aren't ready now. */              \
            die();                                                          \
        }                                                                   \
        mmu_desc->pgtbl_count++;                                            \
        pgtbl[index] = paddr_to_pte((unsigned long)mmu_desc->next_pgtbl,    \
                                    PTE_VALID);                             \
        pgtbl = mmu_desc->next_pgtbl;                                       \
        mmu_desc->next_pgtbl += PGTBL_ENTRY_AMOUNT;                         \
    }

static void __init setup_initial_mapping(struct mmu_desc *mmu_desc,
                                         unsigned long map_start,
                                         unsigned long map_end,
                                         unsigned long pa_start,
                                         unsigned long permissions)
{
    unsigned int index;
    pte_t *pgtbl;
    unsigned long page_addr;
    pte_t pte_to_be_written;
    unsigned long paddr;
    unsigned long tmp_permissions;

    if ( (unsigned long)_start % XEN_PT_LEVEL_SIZE(0) )
    {
        early_printk("(XEN) Xen should be loaded at 4k boundary\n");
        die();
    }

    if ( map_start & ~XEN_PT_LEVEL_MAP_MASK(0) ||
         pa_start & ~XEN_PT_LEVEL_MAP_MASK(0) )
    {
        early_printk("(XEN) map and pa start addresses should be aligned\n");
        /* panic(), BUG() or ASSERT() aren't ready now. */
        die();
    }

    page_addr = map_start;
    while ( page_addr < map_end )
    {
        pgtbl = mmu_desc->pgtbl_base;

        switch (mmu_desc->num_levels)
        {
            case 4: /* Level 3 */
                HANDLE_PGTBL(3);
            case 3: /* Level 2 */
                HANDLE_PGTBL(2);
            case 2: /* Level 1 */
                HANDLE_PGTBL(1);
            case 1: /* Level 0 */
                index = pt_index(0, page_addr);
                paddr = (page_addr - map_start) + pa_start;

                tmp_permissions = permissions;

                if ( is_kernel_text(LINK_TO_LOAD(page_addr)) ||
                     is_kernel_inittext(LINK_TO_LOAD(page_addr)) )
                    tmp_permissions =
                        PTE_EXECUTABLE | PTE_READABLE | PTE_VALID;

                if ( is_kernel_rodata(LINK_TO_LOAD(page_addr)) )
                    tmp_permissions = PTE_READABLE | PTE_VALID;

                pte_to_be_written = paddr_to_pte(paddr, tmp_permissions);

                if ( !pte_is_valid(pgtbl[index]) )
                    pgtbl[index] = pte_to_be_written;
                else
                {
                    /*
                    * get an adresses of current pte and that one to
                    * be written without permission flags
                    */
                    unsigned long curr_pte =
                        pgtbl[index].pte & ~((1 << PTE_PPN_SHIFT) - 1);

                    pte_to_be_written.pte &= ~((1 << PTE_PPN_SHIFT) - 1);

                    if ( curr_pte != pte_to_be_written.pte )
                    {
                        early_printk("PTE that is intended to write isn't the"
                                    "same that the once are overwriting\n");
                        /* panic(), <asm/bug.h> aren't ready now. */
                        die();
                    }
                }
        }

        /* Point to next page */
        page_addr += XEN_PT_LEVEL_SIZE(0);
    }
}

static void __init calc_pgtbl_lvls_num(struct  mmu_desc *mmu_desc)
{
    unsigned long satp_mode = RV_STAGE1_MODE;

    /* Number of page table levels */
    switch (satp_mode)
    {
        case SATP_MODE_SV32:
            mmu_desc->num_levels = 2;
            break;
        case SATP_MODE_SV39:
            mmu_desc->num_levels = 3;
            break;
        case SATP_MODE_SV48:
            mmu_desc->num_levels = 4;
            break;
        default:
            early_printk("(XEN) Unsupported SATP_MODE\n");
            die();
    }
}

static bool __init check_pgtbl_mode_support(struct mmu_desc *mmu_desc,
                                            unsigned long load_start,
                                            unsigned long satp_mode)
{
    bool is_mode_supported = false;
    unsigned int index;
    unsigned int page_table_level = (mmu_desc->num_levels - 1);
    unsigned level_map_mask = XEN_PT_LEVEL_MAP_MASK(page_table_level);

    unsigned long aligned_load_start = load_start & level_map_mask;
    unsigned long aligned_page_size = XEN_PT_LEVEL_SIZE(page_table_level);
    unsigned long xen_size = (unsigned long)(_end - start);

    if ( (load_start + xen_size) > (aligned_load_start + aligned_page_size) )
    {
        early_printk("please place Xen to be in range of PAGE_SIZE "
                     "where PAGE_SIZE is XEN_PT_LEVEL_SIZE( {L3 | L2 | L1} ) "
                     "depending on expected SATP_MODE \n"
                     "XEN_PT_LEVEL_SIZE is defined in <asm/page.h>\n");
        die();
    }

    index = pt_index(page_table_level, aligned_load_start);
    stage1_pgtbl_root[index] = paddr_to_pte(aligned_load_start,
                                            PTE_LEAF_DEFAULT | PTE_EXECUTABLE);

    asm volatile("sfence.vma");
    csr_write(CSR_SATP,
              ((unsigned long)stage1_pgtbl_root >> PAGE_SHIFT) |
              satp_mode << SATP_MODE_SHIFT);

    if ( (csr_read(CSR_SATP) >> SATP_MODE_SHIFT) == satp_mode )
        is_mode_supported = true;

    /* Clean MMU root page table and disable MMU */
    stage1_pgtbl_root[index] = paddr_to_pte(0x0, 0x0);

    csr_write(CSR_SATP, 0);
    asm volatile("sfence.vma");

    return is_mode_supported;
}

/*
 * setup_initial_pagetables:
 *
 * Build the page tables for Xen that map the following:
 *  1. Calculate page table's level numbers.
 *  2. Init mmu description structure.
 *  3. Check that linker addresses range doesn't overlap
 *     with load addresses range
 *  4. Map all linker addresses and load addresses ( it shouldn't
 *     be 1:1 mapped and will be 1:1 mapped only in case if
 *     linker address is equal to load address ) with
 *     RW permissions by default.
 *  5. Setup proper PTE permissions for each section.
 */
void __init setup_initial_pagetables(void)
{
    /*
     * Access to _{stard, end } is always PC-relative
     * thereby when access them we will get load adresses
     * of start and end of Xen
     * To get linker addresses LOAD_TO_LINK() is required
     * to use
     */
    unsigned long load_start    = (unsigned long)_start;
    unsigned long load_end      = (unsigned long)_end;
    unsigned long linker_start  = LOAD_TO_LINK(load_start);
    unsigned long linker_end    = LOAD_TO_LINK(load_end);

    if ( (linker_start != load_start) &&
         (linker_start <= load_end) && (load_start <= linker_end) ) {
        early_printk("(XEN) linker and load address ranges overlap\n");
        die();
    }

    calc_pgtbl_lvls_num(&mmu_desc);

    if ( !check_pgtbl_mode_support(&mmu_desc, load_start, RV_STAGE1_MODE) )
    {
        early_printk("requested MMU mode isn't supported by CPU\n"
                     "Please choose different in <asm/config.h>\n");
        die();
    }

    mmu_desc.pgtbl_base = stage1_pgtbl_root;
    mmu_desc.next_pgtbl = stage1_pgtbl_nonroot;

    setup_initial_mapping(&mmu_desc,
                          linker_start,
                          linker_end,
                          load_start,
                          PTE_LEAF_DEFAULT);

    boot_phys_offset = load_start - linker_start;
}

void __init noinline enable_mmu()
{
    /*
     * Calculate a linker time address of the mmu_is_enabled
     * label and update CSR_STVEC with it.
     * MMU is configured in a way where linker addresses are mapped
     * on load addresses so in a case when linker addresses are not equal
     * to load addresses, after MMU is enabled, it will cause
     * an exception and jump to linker time addresses.
     * Otherwise if load addresses are equal to linker addresses the code
     * after mmu_is_enabled label will be executed without exception.
     */
    csr_write(CSR_STVEC, LOAD_TO_LINK((unsigned long)&&mmu_is_enabled));

    /* Ensure page table writes precede loading the SATP */
    asm volatile("sfence.vma");

    /* Enable the MMU and load the new pagetable for Xen */
    csr_write(CSR_SATP,
              ((unsigned long)stage1_pgtbl_root >> PAGE_SHIFT) |
              RV_STAGE1_MODE << SATP_MODE_SHIFT);

    asm volatile(".align 2");
      mmu_is_enabled:
    /*
     * Stack should be re-inited as:
     * 1. Right now an address of the stack is relative to load time
     *    addresses what will cause an issue in case of load start address
     *    isn't equal to linker start address.
     * 2. Addresses in stack are all load time relative which can be an
     *    issue in case when load start address isn't equal to linker
     *    start address.
     */
    asm volatile ("mv sp, %0" : : "r"((unsigned long)cpu0_boot_stack + STACK_SIZE));

    /*
     * tp register contains an address of physical cpu information.
     * So write physical CPU info of boot cpu to tp register
     * It will be used later by get_processor_id() to get process_id ( look at
     * <asm/processor.h> ):
     *   #define get_processor_id()    (tp->processor_id)
     */
    asm volatile ("mv tp, %0" : : "r"((unsigned long)&pcpu_info[boot_cpu_id]));

    /*
     * We can't return to the caller because the stack was reseted
     * and it may have stash some variable on the stack.
     * Jump to a brand new function as the stack was reseted
    */
    cont_after_mmu_is_enabled();
}

void* __init early_fdt_map(paddr_t fdt_paddr)
{
    unsigned long dt_phys_base = fdt_paddr;
    unsigned long dt_virt_base;
    unsigned long dt_virt_size;

    dt_virt_base = LOAD_TO_LINK((unsigned long)_start) - fdt_totalsize(fdt_paddr);
    dt_virt_base &= XEN_PT_LEVEL_MAP_MASK(0);
    dt_virt_size = LOAD_TO_LINK((unsigned long)_start) - dt_virt_base;

    /* Map device tree */
    setup_initial_mapping(&mmu_desc, dt_virt_base,
                    dt_virt_base + dt_virt_size,
                    dt_phys_base, PTE_LEAF_DEFAULT);

    return (void *)dt_virt_base;
}

unsigned long get_upper_mfn_bound(void)
{
    /* No memory hotplug yet, so current memory limit is the final one. */
    return max_page - 1;
}

void put_page(struct page_info *page)
{
    assert_failed("need to implement");
}

bool get_page(struct page_info *page, const struct domain *domain)
{
    assert_failed("need to implement");

    return false;
}

void put_page_type(struct page_info *page)
{
    return;
}

/* Common code requires get_page_type and put_page_type.
 * We don't care about typecounts so we just do the minimum to make it
 * happy. */
int get_page_type(struct page_info *page, unsigned long type)
{
    return 1;
}

int page_is_ram_type(unsigned long mfn, unsigned long mem_type)
{
    ASSERT_UNREACHABLE();
    return 0;
}

unsigned long domain_get_maximum_gpfn(struct domain *d)
{
    assert_failed("need to be implented\n");
    return 0;
}

void flush_page_to_ram(unsigned long mfn, bool sync_icache)
{
    assert_failed("need to be implented\n");
}

int xenmem_add_to_physmap_one(struct domain *d, unsigned int space,
                              union add_to_physmap_extra extra,
                              unsigned long idx, gfn_t gfn)
{
    WARN();

    return 0;
}

struct domain *page_get_owner_and_reference(struct page_info *page)
{
    assert_failed("need to be implented\n");

    return NULL;
}

paddr_t __virt_to_maddr(vaddr_t va)
{
    assert_failed("need to be implented\n");

    return 0;
}

long arch_memory_op(int op, XEN_GUEST_HANDLE_PARAM(void) arg)
{
    WARN();

    return 0;
}

int steal_page(struct domain *d, struct page_info *page, unsigned int memflags)
{
    return -EOPNOTSUPP;
}

void arch_dump_shared_mem_info(void)
{
    WARN();
}

