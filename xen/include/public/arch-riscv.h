/* SPDX-License-Identifier: MIT */
/*
 * arch-riscv.h
 *
 * Guest OS interface to RISC-V Xen.
 * Initially based on the ARM implementation
 *
 * Copyright 2019 (C) Alistair Francis <alistair.francis@wdc.com>
 */

#ifndef __XEN_PUBLIC_ARCH_RISCV_H__
#define __XEN_PUBLIC_ARCH_RISCV_H__

#define  int64_aligned_t  int64_t __attribute__((aligned(8)))
#define uint64_aligned_t uint64_t __attribute__((aligned(8)))

#ifndef __ASSEMBLY__
#define ___DEFINE_XEN_GUEST_HANDLE(name, type)                  \
    typedef union { type *p; unsigned long q; }                 \
        __guest_handle_ ## name;                                \
    typedef union { type *p; uint64_aligned_t q; }              \
        __guest_handle_64_ ## name

/*
 * XEN_GUEST_HANDLE represents a guest pointer, when passed as a field
 * in a struct in memory. On RISCV is always 8 bytes sizes and 8 bytes
 * aligned.
 * XEN_GUEST_HANDLE_PARAM represents a guest pointer, when passed as an
 * hypercall argument. It is 4 bytes on aarch32 and 8 bytes on aarch64.
 */
#define __DEFINE_XEN_GUEST_HANDLE(name, type) \
    ___DEFINE_XEN_GUEST_HANDLE(name, type);   \
    ___DEFINE_XEN_GUEST_HANDLE(const_##name, const type)
#define DEFINE_XEN_GUEST_HANDLE(name)   __DEFINE_XEN_GUEST_HANDLE(name, name)
#define __XEN_GUEST_HANDLE(name)        __guest_handle_64_ ## name
#define XEN_GUEST_HANDLE(name)          __XEN_GUEST_HANDLE(name)
#define XEN_GUEST_HANDLE_PARAM(name)    __guest_handle_ ## name
#define set_xen_guest_handle_raw(hnd, val)                  \
    do {                                                    \
        typeof(&(hnd)) _sxghr_tmp = &(hnd);                 \
        _sxghr_tmp->q = 0;                                  \
        _sxghr_tmp->p = val;                                \
    } while ( 0 )
#define set_xen_guest_handle(hnd, val) set_xen_guest_handle_raw(hnd, val)

typedef uint64_t xen_pfn_t;
#define PRI_xen_pfn PRIx64
#define PRIu_xen_pfn PRIu64

typedef uint64_t xen_ulong_t;
#define PRI_xen_ulong PRIx64

#if defined(__XEN__) || defined(__XEN_TOOLS__)
#if defined(__GNUC__) && !defined(__STRICT_ANSI__)
# define __DECL_REG(n64, n32) uint64_t n64
#else
# define __DECL_REG(n64, n32) uint64_t n64
#endif
struct vcpu_guest_core_regs {
    __DECL_REG(zero, zero);
    __DECL_REG(ra, ra);
    __DECL_REG(sp, sp);
    __DECL_REG(gp, gp);
    __DECL_REG(tp, tp);
    __DECL_REG(t0, t0);
    __DECL_REG(t1, t1);
    __DECL_REG(t2, t2);
    __DECL_REG(s0, s0);
    __DECL_REG(s1, s1);
    __DECL_REG(a0, a0);
    __DECL_REG(a1, a1);
    __DECL_REG(a2, a2);
    __DECL_REG(a3, a3);
    __DECL_REG(a4, a4);
    __DECL_REG(a5, a5);
    __DECL_REG(a6, a6);
    __DECL_REG(a7, a7);
    __DECL_REG(s2, s2);
    __DECL_REG(s3, s3);
    __DECL_REG(s4, s4);
    __DECL_REG(s5, s5);
    __DECL_REG(s6, s6);
    __DECL_REG(s7, s7);
    __DECL_REG(s8, s8);
    __DECL_REG(s9, s9);
    __DECL_REG(s10, s10);
    __DECL_REG(s11, s11);
    __DECL_REG(t3, t3);
    __DECL_REG(t4, t4);
    __DECL_REG(t5, t5);
    __DECL_REG(t6, t6);
    __DECL_REG(sepc, sepc);
    __DECL_REG(sstatus, sstatus);
    __DECL_REG(hstatus, hstatus);
}; typedef struct vcpu_guest_core_regs vcpu_guest_core_regs_t;

#undef __DECL_REG

struct vcpu_guest_context {
#define _VGCF_online                   0
#define VGCF_online                    (1<<_VGCF_online)
    uint32_t flags;                         /* VGCF_* */

    struct vcpu_guest_core_regs user_regs;  /* Core CPU registers */
};
typedef struct vcpu_guest_context vcpu_guest_context_t;
DEFINE_XEN_GUEST_HANDLE(vcpu_guest_context_t);

struct xen_arch_domainconfig {
    uint64_t imsic_base_addr;  /* Guest-visible IMSIC base address */
};

/*
 * 16MB == 4096 pages reserved for guest to use as a region to map its
 * grant table in.
 */
#define GUEST_GNTTAB_BASE xen_mk_ullong(0x38000000)
#define GUEST_GNTTAB_SIZE xen_mk_ullong(0x01000000)

#define GUEST_MAGIC_BASE  xen_mk_ullong(0x39000000)
#define GUEST_MAGIC_SIZE  xen_mk_ullong(0x01000000)

#define GUEST_RAM_BANKS   2

/*
 * The way to find the extended regions (to be exposed to the guest as unused
 * address space) relies on the fact that the regions reserved for the RAM
 * below are big enough to also accommodate such regions.
 */
#define GUEST_RAM0_BASE   xen_mk_ullong(0x80000000) /* 3GB of low RAM @ 1GB */
#define GUEST_RAM0_SIZE   xen_mk_ullong(0x40000000)

#define GUEST_RAM1_BASE   xen_mk_ullong(0x0200000000) /* 1016GB of RAM @ 8GB */
#define GUEST_RAM1_SIZE   xen_mk_ullong(0xfe00000000)
/* Largest amount of actual RAM, not including holes */
#define GUEST_RAM_MAX     (GUEST_RAM0_SIZE + GUEST_RAM1_SIZE)
/* Suitable for e.g. const uint64_t ramfoo[] = GUEST_RAM_BANK_FOOS; */
#define GUEST_RAM_BANK_BASES   { GUEST_RAM0_BASE, GUEST_RAM1_BASE }
#define GUEST_RAM_BANK_SIZES   { GUEST_RAM0_SIZE, GUEST_RAM1_SIZE }

#define GUEST_RAM_BASE    GUEST_RAM0_BASE /* Lowest RAM address */

/*
 * Each vCPU gets one 4KB MMIO interrupt file in the guest IMSIC.
 * This matches IMSIC_MMIO_PAGE_SZ in xen/arch/riscv/include/asm/imsic.h,
 * duplicated here so it is accessible from the toolstack (tools/).
 */
#define GUEST_IMSIC_MMIO_PAGE_SZ  xen_mk_ullong(0x1000)

/* Interrupt */
#define GUEST_EVTCHN_IRQ_ID  1  /* Supervisor software interrupt (IRQ_S_SOFT). Must match IRQ_S_SOFT in asm/riscv_encoding.h */

#endif /* __XEN__ || __XEN_TOOLS__ */

struct arch_vcpu_info {
};
typedef struct arch_vcpu_info arch_vcpu_info_t;

struct arch_shared_info {
};
typedef struct arch_shared_info arch_shared_info_t;

/* Maximum number of virtual CPUs in legacy multi-processor guests. */
/* Only one. All other VCPUS must use VCPUOP_register_vcpu_info */
#define XEN_LEGACY_MAX_VCPUS 1

#endif /* __ASSEMBLY__ */

#ifndef __ASSEMBLY__
/* Stub definition of PMU structure */
typedef struct xen_pmu_arch { uint8_t dummy; } xen_pmu_arch_t;
#endif

#endif /*  __XEN_PUBLIC_ARCH_RISCV_H__ */

/*
 * Local variables:
 * mode: C
 * c-file-style: "BSD"
 * c-basic-offset: 4
 * tab-width: 4
 * indent-tabs-mode: nil
 * End:
 */
