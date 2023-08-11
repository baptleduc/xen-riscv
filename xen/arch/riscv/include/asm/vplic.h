#ifndef __ASM_VPLIC_H__
#define __ASM_VPLIC_H__

#include <xen/types.h>
#include <asm/gic.h>

#define MAX_SOURCES 1024
#define MAX_CONTEXTS 15872

#define to_plic(v) container_of(v, struct vplic, base)

struct context {
    uint32_t enable[MAX_SOURCES/32];
};

struct vplic {
    struct vgic base;
    unsigned int num_contexts;
    struct context *contexts;
    unsigned long addr;
};

struct vplic *vplic_alloc(struct vcpu *vcpu);

#endif /* __ASM_VPLIC_H__ */
