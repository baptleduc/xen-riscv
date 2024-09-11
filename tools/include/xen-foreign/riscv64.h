/* SPDX-License-Identifier: MIT */
/*
 * public xen defines and struct for riscv64
 * generated from xen/arch-riscv.h xen/xen.h by mkheader.py -- DO NOT EDIT
 */

#ifndef __FOREIGN_RISCV64_H_TMP__
#define __FOREIGN_RISCV64_H_TMP__ 1


#define __riscv_RISCV 1
#if defined(__GNUC__) && !defined(__STRICT_ANSI__)
# define __align8__ __attribute__((aligned (8)))
#else
# define __DECL_REG(n64, n32) uint64_t n64
# define __align8__ FIXME
#endif

#define XEN_LEGACY_MAX_VCPUS_RISCV64 1
#define MAX_GUEST_CMDLINE_RISCV64 1024

#define riscv64_has_no_vcpu_cr_regs 1

#define riscv64_has_no_vcpu_ar_regs 1

#define riscv64_has_no_start_info 1

#define riscv64_has_no_trap_info 1

#define riscv64_has_no_cpu_user_regs 1

struct vcpu_guest_core_regs_riscv64 {
};
typedef struct vcpu_guest_core_regs_riscv64 vcpu_guest_core_regs_riscv64_t;

struct vcpu_guest_context_riscv64 {
};
typedef struct vcpu_guest_context_riscv64 vcpu_guest_context_riscv64_t;

struct arch_vcpu_info_riscv64 {
};
typedef struct arch_vcpu_info_riscv64 arch_vcpu_info_riscv64_t;

struct vcpu_time_info_riscv64 {
    uint32_t version;
    uint32_t pad0;
    uint64_t tsc_timestamp;
    uint64_t system_time;
    uint32_t tsc_to_system_mul;
    int8_t   tsc_shift;
#if __XEN_INTERFACE_VERSION__ > 0x040600
    uint8_t  flags;
    uint8_t  pad1[2];
#else
    int8_t   pad1[3];
#endif
};
typedef struct vcpu_time_info_riscv64 vcpu_time_info_riscv64_t;

struct vcpu_info_riscv64 {
    uint8_t evtchn_upcall_pending;
#ifdef XEN_HAVE_PV_UPCALL_MASK
    uint8_t evtchn_upcall_mask;
#else
    uint8_t pad0;
#endif
    __align8__ uint64_t evtchn_pending_sel;
    struct arch_vcpu_info_riscv64 arch;
    vcpu_time_info_riscv64_t time;
};
typedef struct vcpu_info_riscv64 vcpu_info_riscv64_t;

struct arch_shared_info_riscv64 {
};
typedef struct arch_shared_info_riscv64 arch_shared_info_riscv64_t;

struct shared_info_riscv64 {
    struct vcpu_info_riscv64 vcpu_info[XEN_LEGACY_MAX_VCPUS_RISCV64];
    __align8__ uint64_t evtchn_pending[sizeof(uint64_t) * 8];
    __align8__ uint64_t evtchn_mask[sizeof(uint64_t) * 8];
    uint32_t wc_version;
    uint32_t wc_sec;
    uint32_t wc_nsec;
#if !defined(__i386___RISCV64)
    uint32_t wc_sec_hi;
# define xen_wc_sec_hi wc_sec_hi
#elif !defined(__XEN__) && !defined(__XEN_TOOLS__)
# define xen_wc_sec_hi arch.wc_sec_hi
#endif
    struct arch_shared_info_riscv64 arch;
};
typedef struct shared_info_riscv64 shared_info_riscv64_t;



#endif /* __FOREIGN_RISCV64_H_TMP__ */