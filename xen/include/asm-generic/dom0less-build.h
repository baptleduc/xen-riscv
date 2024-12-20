/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef __ASM_GENERIC_DOM0LESS_BUILD
#define __ASM_GENERIC_DOM0LESS_BUILD

#include <xen/stdbool.h>

#ifdef CONFIG_DOM0LESS_BOOT

#include <public/event_channel.h>
#include <public/domctl.h>

void create_domUs(void);
bool is_dom0less_mode(void);

int construct_domU(struct domain *d, const struct dt_device_node *node);

struct xen_domctl_createdomain arch_xen_domctl_createdomain(void);
void arch_create_domus(struct dt_device_node *node,
                       struct xen_domctl_createdomain *d_cfg,
                       unsigned int flags);

/* TODO: should be separate header <xen/domain-build.h> ? */
// typedef bool (*alloc_domheap_mem_cb)(struct domain *d, struct page_info *pg,
//                                      unsigned int order, void *extra);
// bool allocate_domheap_memory(struct domain *d, paddr_t tot_size,
//                              alloc_domheap_mem_cb cb, void *extra);

struct kernel_info;
int domain_handle_dtb_bootmodule(struct domain *d,
                                 struct kernel_info *kinfo);

int make_gic_domU_node(struct kernel_info *kinfo);

#ifdef CONFIG_SBSA_VUART_CONSOLE
int make_vpl011_uart_node(struct kernel_info *kinfo);
#endif

void arch_hvm_param_store_evtchn(struct domain *d,
                                 evtchn_alloc_unbound_t evtchn);

void arch_hvm_param_store_pfn(struct domain *d, uint64_t val);

void set_domain_type(struct domain *d, struct kernel_info *kinfo);
int init_vuart(struct domain *d, struct kernel_info *kinfo);

#else /* !CONFIG_DOM0LESS_BOOT */

static inline void create_domUs(void) {}
static inline bool is_dom0less_mode(void)
{
    return false;
}

#endif /* CONFIG_DOM0LESS_BOOT */

static inline unsigned int get_allocation_size(paddr_t size)
{
    /*
     * get_order_from_bytes returns the order greater than or equal to
     * the given size, but we need less than or equal. Adding one to
     * the size pushes an evenly aligned size into the next order, so
     * we can then unconditionally subtract 1 from the order which is
     * returned.
     */
    return get_order_from_bytes(size + 1) - 1;
}

#endif /* __ASM_GENERIC_DOM0LESS_BUILD */

/*
 * Local variables:
 * mode: C
 * c-file-style: "BSD"
 * c-basic-offset: 4
 * indent-tabs-mode: nil
 * End:
 */
