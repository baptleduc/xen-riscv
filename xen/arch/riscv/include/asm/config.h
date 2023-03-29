#ifndef __RISCV_CONFIG_H__
#define __RISCV_CONFIG_H__

#include <xen/const.h>
#include <xen/page-size.h>

/*
 * RISC-V64 Layout:
 *
 * From the riscv-privileged doc:
 *   When mapping between narrower and wider addresses,
 *   RISC-V zero-extends a narrower physical address to a wider size.
 *   The mapping between 64-bit virtual addresses and the 39-bit usable
 *   address space of Sv39 is not based on zero-extension but instead
 *   follows an entrenched convention that allows an OS to use one or
 *   a few of the most-significant bits of a full-size (64-bit) virtual
 *   address to quickly distinguish user and supervisor address regions.
 *
 * It means that:
 *   top VA bits are simply ignored for the purpose of translating to PA.
 *
 * The similar is true for other Sv{32, 39, 48, 57}.
 *
 * ============================================================================
 *    Start addr    |   End addr        |  Size  | VM area description
 * ============================================================================
 * FFFFFFFFC0000000 |  FFFFFFFFC0200000 |  2 MB  | Xen
 * FFFFFFFFC0200000 |  FFFFFFFFC0600000 |  4 MB  | FDT
 * FFFFFFFFC0600000 |  FFFFFFFFC0800000 |  2 MB  | Fixmap
 *     .................. unused ..................
 * 0000003200000000 |  0000007f40000000 | 331 GB | Direct map(L2 slot: 200-509)
 * 0000003100000000 |  0000003140000000 |  1 GB  | Frametable(L2 slot: 196-197)
 * 0000003080000000 |  00000030c0000000 |  1 GB  | VMAP (L2 slot: 194-195)
 *     .................. unused ..................
 * ============================================================================
 */

#if defined(CONFIG_RISCV_64)
# define LONG_BYTEORDER 3
# define ELFSIZE 64
# define MAX_VIRT_CPUS 128u
#else
# error "Unsupported RISCV variant"
#endif

#define BYTES_PER_LONG (1 << LONG_BYTEORDER)
#define BITS_PER_LONG  (BYTES_PER_LONG << 3)
#define POINTER_ALIGN  BYTES_PER_LONG

#define BITS_PER_LLONG 64

/* xen_ulong_t is always 64 bits */
#define BITS_PER_XEN_ULONG 64

#define CONFIG_RISCV_L1_CACHE_SHIFT 6
#define CONFIG_PAGEALLOC_MAX_ORDER  18
#define CONFIG_DOMU_MAX_ORDER       9
#define CONFIG_HWDOM_MAX_ORDER      10

#define OPT_CONSOLE_STR "dtuart"
#define INVALID_VCPU_ID MAX_VIRT_CPUS

#define FRAMETABLE_VIRT_START  GB(5)
#define FRAMETABLE_SIZE        GB(1)
#define FRAMETABLE_NR          (FRAMETABLE_SIZE / sizeof(*frame_table))
#define FRAMETABLE_VIRT_END    (FRAMETABLE_VIRT_START + FRAMETABLE_SIZE - 1)

/* Linkage for RISCV */
#ifdef __ASSEMBLY__
#define ALIGN .align 4

#define ENTRY(name)                                \
  .globl name;                                     \
  ALIGN;                                           \
  name:
#endif

#ifdef CONFIG_RISCV_64
#define XEN_VIRT_START 0xFFFFFFFFC0000000 /* (_AC(-1, UL) + 1 - GB(1)) */
#else
#error "RV32 isn't supported"
#endif

#define HYPERVISOR_VIRT_START XEN_VIRT_START

#define SMP_CACHE_BYTES (1 << 6)

#define STACK_SIZE PAGE_SIZE

#ifdef CONFIG_RISCV_64
#define RV_STAGE1_MODE SATP_MODE_SV39
#else
#define RV_STAGE1_MODE SATP_MODE_SV32
#endif

#endif /* __RISCV_CONFIG_H__ */
/*
 * Local variables:
 * mode: C
 * c-file-style: "BSD"
 * c-basic-offset: 4
 * indent-tabs-mode: nil
 * End:
 */
