/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef ASM__RISCV__DOMAIN_H
#define ASM__RISCV__DOMAIN_H

#include <xen/mm.h>
#include <xen/spinlock.h>
#include <xen/xmalloc.h>
#include <public/hvm/params.h>

#include <asm/p2m.h>
#include <asm/vtimer.h>

struct hvm_domain
{
    uint64_t              params[HVM_NR_PARAMS];
};

struct arch_vcpu_io {
};

struct vintc;
struct arch_vcpu
{
    /* Callee-saved registers and tp, gp, ra */
    struct
    {
        register_t s0;
        register_t s1;
        register_t s2;
        register_t s3;
        register_t s4;
        register_t s5;
        register_t s6;
        register_t s7;
        register_t s8;
        register_t s9;
        register_t s10;
        register_t s11;

        register_t sp;
        register_t gp;

        /* ra is used to jump to guest when creating new vcpu */
        register_t ra;
    } saved_context;

    struct cpu_info *cpu_info;
    void *stack;
    struct vintc *vintc;
    struct vtimer vtimer;
    bool vtimer_initialized;

    /* CSRs */
    register_t hstatus;
    register_t hedeleg;
    register_t hideleg;
    register_t hvip;
    register_t hip;
    register_t hie;
    register_t hgeie;
    register_t henvcfg;
    register_t hcounteren;
    register_t htimedelta;
    register_t htval;
    register_t htinst;
    register_t hgatp;
    register_t hstateen0;
#ifdef CONFIG_32BIT
    register_t henvcfgh;
    register_t htimedeltah;
#endif

    /* VCSRs */
    register_t vsstatus;
    register_t vsip;
    register_t vsie;
    register_t vstvec;
    register_t vsscratch;
    register_t vscause;
    register_t vstval;
    register_t vsatp;

}  __cacheline_aligned;

struct paging_domain {
    spinlock_t lock;
    /* Free P2M pages from the pre-allocated P2M pool */
    struct page_list_head p2m_freelist;
    /* Number of pages from the pre-allocated P2M pool */
    unsigned long p2m_total_pages;
};

struct arch_domain
{
    struct hvm_domain hvm;

    struct p2m_domain p2m;

    struct paging_domain paging;
};

#include <xen/sched.h>

/*
 * Is the domain using the host memory layout?
 *
 * Direct-mapped domain will always have the RAM mapped with GFN == MFN.
 * To avoid any trouble finding space, it is easier to force using the
 * host memory layout.
 *
 * The hardware domain will use the host layout regardless of
 * direct-mapped because some OS may rely on a specific address ranges
 * for the devices.
 */
#define domain_use_host_layout(d) (is_domain_direct_mapped(d) || \
                                   is_hardware_domain(d))

static inline struct vcpu_guest_context *alloc_vcpu_guest_context(void)
{
    return xmalloc(struct vcpu_guest_context);
}

static inline void free_vcpu_guest_context(struct vcpu_guest_context *vgc)
{
    xfree(vgc);
}

struct guest_memory_policy {};
static inline void update_guest_memory_policy(struct vcpu *v,
                                              struct guest_memory_policy *gmp)
{}

static inline void arch_vcpu_block(struct vcpu *v) {}

#endif /* ASM__RISCV__DOMAIN_H */

/*
 * Local variables:
 * mode: C
 * c-file-style: "BSD"
 * c-basic-offset: 4
 * indent-tabs-mode: nil
 * End:
 */
