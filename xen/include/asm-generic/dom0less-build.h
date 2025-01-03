/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef __ASM_GENERIC_DOM0LESS_BUILD_H__
#define __ASM_GENERIC_DOM0LESS_BUILD_H__

#include <xen/stdbool.h>

#ifdef CONFIG_DOM0LESS_BOOT

#include <public/domctl.h>

struct kernel_info;
struct dt_device_node;

void create_domUs(void);
bool is_dom0less_mode(void);

int construct_domU(struct domain *d, const struct dt_device_node *node);

struct xen_domctl_createdomain arch_xen_domctl_createdomain(void);
void arch_create_domus(struct dt_device_node *node,
                       struct xen_domctl_createdomain *d_cfg,
                       unsigned int flags);

int init_vuart(struct domain *d, struct kernel_info *kinfo,
               const struct dt_device_node *node);

int make_intc_domU_node(struct kernel_info *kinfo);
int make_arch_nodes(struct kernel_info *kinfo);

void set_domain_type(struct domain *d, struct kernel_info *kinfo);

int init_intc_phandle(struct kernel_info *kinfo, const char *name,
                      const int node_next, const void *pfdt);

#else /* !CONFIG_DOM0LESS_BOOT */

static inline void create_domUs(void) {}
static inline bool is_dom0less_mode(void)
{
    return false;
}

#endif /* CONFIG_DOM0LESS_BOOT */

#endif /* __ASM_GENERIC_DOM0LESS_BUILD_H__ */

/*
 * Local variables:
 * mode: C
 * c-file-style: "BSD"
 * c-basic-offset: 4
 * indent-tabs-mode: nil
 * End:
 */
