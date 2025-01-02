/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef __ASM_GENERIC_DOMAIN_BUILD_BUILD
#define __ASM_GENERIC_DOMAIN_BUILD_BUILD

#include <xen/types.h>

struct domain;
struct page_info;
struct kernel_info;
struct membanks;

typedef bool (*alloc_domheap_mem_cb)(struct domain *d, struct page_info *pg,
                                     unsigned int order, void *extra);
bool allocate_domheap_memory(struct domain *d, paddr_t tot_size,
                             alloc_domheap_mem_cb cb, void *extra);

bool allocate_bank_memory(struct kernel_info *kinfo, gfn_t sgfn,
                          paddr_t tot_size);
void allocate_memory(struct domain *d, struct kernel_info *kinfo);
int construct_domain(struct domain *d, struct kernel_info *kinfo);
int make_chosen_node(const struct kernel_info *kinfo);
int make_cpus_node(const struct domain *d, void *fdt);
int make_hypervisor_node(struct domain *d, const struct kernel_info *kinfo,
                         int addrcells, int sizecells);
int make_memory_node(const struct kernel_info *kinfo, int addrcells,
                     int sizecells, const struct membanks *mem);
int make_timer_node(const struct kernel_info *kinfo);

unsigned int get_allocation_size(paddr_t size);


#endif /* __ASM_GENERIC_DOMAIN_BUILD_BUILD */

/*
 * Local variables:
 * mode: C
 * c-file-style: "BSD"
 * c-basic-offset: 4
 * indent-tabs-mode: nil
 * End:
 */
