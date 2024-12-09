/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef __ASM_GENERIC_DOM0LESS_BUILD_H__
#define __ASM_GENERIC_DOM0LESS_BUILD_H__

#include <xen/stdbool.h>

#ifdef CONFIG_DOM0LESS_BOOT

#include <public/domctl.h>

void create_domUs(void);
bool is_dom0less_mode(void);

int construct_domU(struct domain *d, const struct dt_device_node *node);

struct xen_domctl_createdomain arch_xen_domctl_createdomain(void);
void arch_create_domus(struct dt_device_node *node,
                       struct xen_domctl_createdomain *d_cfg,
                       unsigned int flags);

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
