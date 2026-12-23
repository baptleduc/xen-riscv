/* SPDX-License-Identifier: GPL-2.0-only */

#include <xen/domain_page.h>
#include <xen/page-size.h>
#include <xen/sched.h>
#include <xen/string.h>

#include <asm/guest_access.h>
#include <asm/traps.h>

#define COPY_from_guest     0U
#define COPY_to_guest       BIT(0, U)
#define COPY_gpa            0U
#define COPY_gva            BIT(1, U)

typedef union
{
    struct
    {
        struct vcpu *v;
    } gva;

    struct
    {
        struct domain *d;
    } gpa;
} copy_info_t;

#define GVA_INFO(vcpu) ((copy_info_t) { .gva = { vcpu } })
#define GPA_INFO(domain) ((copy_info_t) { .gpa = { domain } })

static struct page_info *translate_get_page(copy_info_t info, uint64_t addr,
                                            bool gva, bool write)
{
    p2m_type_t p2mt;
    struct page_info *page;

    /*
     * Not implemented yet.
     *
     * If gva == true, the operation will likely require a struct vcpu
     * rather than just a struct domain. For this reason copy_info_t is
     * already passed here instead of only struct domain.
     */
    BUG_ON(gva);

    page = get_page_from_gfn(info.gpa.d, paddr_to_pfn(addr), &p2mt, P2M_ALLOC);

    if ( !page )
        return NULL;

    if ( write ? p2mt != p2m_ram_rw : !p2m_is_ram(p2mt) )
    {
        put_page(page);
        return NULL;
    }

    return page;
}

static unsigned long copy_guest(void *buf, uint64_t addr, unsigned long len,
                                copy_info_t info, unsigned int flags)
{
    unsigned int offset = PAGE_OFFSET(addr);

    BUILD_BUG_ON((sizeof(addr)) < sizeof(vaddr_t));
    BUILD_BUG_ON((sizeof(addr)) < sizeof(paddr_t));

    while ( len )
    {
        void *p;
        unsigned long size = min(len, PAGE_SIZE + 0UL - offset);
        struct page_info *page;

        page = translate_get_page(info, addr, flags & COPY_gva,
                                  flags & COPY_to_guest);
        if ( !page )
            return len;

        p = __map_domain_page(page);
        p += offset;
        if ( flags & COPY_to_guest )
        {
            /*
             * buf will be NULL when the caller request to zero the
             * guest memory.
             */
            if ( buf )
                memcpy(p, buf, size);
            else
                memset(p, 0, size);
        }
        else
            memcpy(buf, p, size);

        unmap_domain_page(p);
        put_page(page);
        len -= size;
        buf += size;
        addr += size;

        /*
         * After the first iteration, guest virtual address is correctly
         * aligned to PAGE_SIZE.
         */
        offset = 0;
    }

    return 0;
}

unsigned long copy_to_guest_phys(struct domain *d, paddr_t gpa, void *buf,
                                 unsigned long len)
{
    return copy_guest(buf, gpa, len, GPA_INFO(d),
                      COPY_to_guest | COPY_gpa);
}

/*
 * Read the 16-bit instruction parcel at @addr with hlvx.hu. On a fault,
 * @trap is filled in and ~0 is returned.
 */
static unsigned long read_guest_insn_parcel(unsigned long addr,
                                            struct trap_info *trap)
{
    unsigned long val = ~0UL;

    asm volatile ( "\n"
        "1: hlvx.hu %[val], (%[addr])\n"
        "2:\n"
        ASM_EXTABLE_TRAP_INFO(1b, 2b, %[ti])
        : [val] "+&r" (val), "+m" (*trap)
        : [addr] "r" (addr), [ti] "r" (trap) );

    return val;
}

unsigned long read_guest_insn(unsigned long guest_addr, unsigned int xlen,
                              struct trap_info *trap)
{
    unsigned long mask, val;

    ASSERT(xlen && xlen <= BITS_PER_LONG);

    /*
     * The guest's addresses are taken modulo 2^XLEN, XLEN being its own. The
     * spec doesn't say whether hlvx does so where that is narrower than Xen's,
     * so do it here: bits of @guest_addr above XLEN are to be ignored, and
     * the address of the second parcel has to wrap around as the guest's
     * own fetch would.
     */
    mask = GENMASK(xlen - 1, 0);

    /*
     * hlvx uses hstatus.SPVP for the privilege of the access, and the live
     * vsatp/hgatp for the translation. Xen never installs a value of its own
     * in hstatus (it is only saved on trap entry and restored before sret)
     * and it doesn't reschedule before returning to the guest, so all three
     * still belong to the vCPU which trapped.
     */
    val = read_guest_insn_parcel(guest_addr & mask, trap);

    if ( !trap->scause && !INSN_IS_16BIT(val) )
        val |= read_guest_insn_parcel((guest_addr + 2) & mask, trap) << 16;

    /*
     * Although HLVX instructions' explicit memory accesses require execute
     * permissions, they still raise the same exceptions as other load
     * instructions, rather than raising fetch exceptions instead.
     */
    if ( trap->scause == CAUSE_LOAD_PAGE_FAULT )
        trap->scause = CAUSE_FETCH_PAGE_FAULT;
    else if ( trap->scause == CAUSE_LOAD_ACCESS )
        trap->scause = CAUSE_FETCH_ACCESS;

    return val;
}

unsigned long read_guest_ulong(unsigned long guest_addr, unsigned int xlen,
                               struct trap_info *trap)
{
    /*
     * Poison the result: if the access faults, the fixup skips over the load
     * without writing it. Callers must check trap->scause.
     */
    unsigned long val = ~0UL;

    ASSERT(xlen == 32 || xlen == BITS_PER_LONG);

    /*
     * The guest's addresses are taken modulo 2^XLEN, XLEN being its own: as
     * for hlvx (see read_guest_insn()), the spec doesn't say whether hlv does
     * so where that is narrower than Xen's.
     */
    guest_addr &= GENMASK(xlen - 1, 0);

    /*
     * hlv uses hstatus.SPVP for the privilege of the access, and the live
     * vsatp/hgatp for the translation, all of which still belong to the vCPU
     * which trapped (see read_guest_insn()).
     */
#ifdef CONFIG_RISCV_64
    if ( xlen == 32 )
    {
        asm volatile ( "\n"
            "1: hlv.wu %[val], (%[addr])\n"
            "2:\n"
            ASM_EXTABLE_TRAP_INFO(1b, 2b, %[ti])
            : [val] "+&r" (val), "+m" (*trap)
            : [addr] "r" (guest_addr), [ti] "r" (trap) );

        return val;
    }
#endif

    asm volatile ( "\n"
#if defined(CONFIG_RISCV_64)
        "1: hlv.d %[val], (%[addr])\n"
#elif defined(CONFIG_RISCV_32)
        "1: hlv.w %[val], (%[addr])\n"
#else
# error "unsupported RISC-V variant: no hlv for a machine word"
#endif
        "2:\n"
        ASM_EXTABLE_TRAP_INFO(1b, 2b, %[ti])
        : [val] "+&r" (val), "+m" (*trap)
        : [addr] "r" (guest_addr), [ti] "r" (trap) );

    return val;
}
