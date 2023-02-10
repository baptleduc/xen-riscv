#ifndef _ASM_RISCV_PAGE_H
#define _ASM_RISCV_PAGE_H

#include <xen/const.h>
#include <xen/types.h>

#define VPN_MASK                    ((unsigned long)(PAGETABLE_ENTRIES - 1))

#define XEN_PT_LEVEL_ORDER(lvl)     ((lvl) * PAGETABLE_ORDER)
#define XEN_PT_LEVEL_SHIFT(lvl)     (XEN_PT_LEVEL_ORDER(lvl) + PAGE_SHIFT)
#define XEN_PT_LEVEL_SIZE(lvl)      (_AT(paddr_t, 1) << XEN_PT_LEVEL_SHIFT(lvl))
#define XEN_PT_LEVEL_MAP_MASK(lvl)  (~(XEN_PT_LEVEL_SIZE(lvl) - 1))
#define XEN_PT_LEVEL_MASK(lvl)      (VPN_MASK << XEN_PT_LEVEL_SHIFT(lvl))

#define PTE_VALID                   BIT(0, UL)
#define PTE_READABLE                BIT(1, UL)
#define PTE_WRITABLE                BIT(2, UL)
#define PTE_EXECUTABLE              BIT(3, UL)
#define PTE_USER                    BIT(4, UL)
#define PTE_GLOBAL                  BIT(5, UL)
#define PTE_ACCESSED                BIT(6, UL)
#define PTE_DIRTY                   BIT(7, UL)
#define PTE_RSW                     (BIT(8, UL) | BIT(9, UL))

#define PTE_LEAF_DEFAULT            (PTE_VALID | PTE_READABLE | PTE_WRITABLE)
#define PTE_TABLE                   (PTE_VALID)

/* Calculate the offsets into the pagetables for a given VA */
#define pt_linear_offset(lvl, va)   ((va) >> XEN_PT_LEVEL_SHIFT(lvl))

#define pt_index(lvl, va) pt_linear_offset(lvl, (va) & XEN_PT_LEVEL_MASK(lvl))

/* Page Table entry */
typedef struct {
#ifdef CONFIG_RISCV_64
    uint64_t pte;
#else
    uint32_t pte;
#endif
} pte_t;

#define pte_to_addr(x) (((x) >> PTE_PPN_SHIFT) << PAGE_SHIFT)

#define addr_to_pte(x) (((x) >> PAGE_SHIFT) << PTE_PPN_SHIFT)

static inline pte_t paddr_to_pte(const paddr_t paddr,
                                 const unsigned long permissions)
{
    unsigned long tmp = addr_to_pte(paddr);
    return (pte_t) { .pte = tmp | permissions };
}

static inline paddr_t pte_to_paddr(const pte_t pte)
{
    return pte_to_addr(pte.pte);
}

static inline bool pte_is_valid(const pte_t p)
{
    return p.pte & PTE_VALID;
}

#endif /* _ASM_RISCV_PAGE_H */
