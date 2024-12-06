/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef ASM__RISCV__CPUFEATURE_H
#define ASM__RISCV__CPUFEATURE_H

#ifndef __ASSEMBLY__

#define RISCV_ISA_EXT_a     ('a' - 'a')
#define RISCV_ISA_EXT_c     ('c' - 'a')
#define RISCV_ISA_EXT_d     ('d' - 'a')
#define RISCV_ISA_EXT_f     ('f' - 'a')
#define RISCV_ISA_EXT_h     ('h' - 'a')
#define RISCV_ISA_EXT_i     ('i' - 'a')
#define RISCV_ISA_EXT_m     ('m' - 'a')
#define RISCV_ISA_EXT_q     ('q' - 'a')
#define RISCV_ISA_EXT_v     ('v' - 'a')

/*
 * Increse this to higher value as kernel support more ISA extensions.
 */
#define RISCV_ISA_EXT_MAX   128

#define RISCV_ISA_EXT_SxAIA     RISCV_ISA_EXT_SSAIA

/*
 * These macros represent the logical IDs of each multi-letter RISC-V ISA
 * extension and are used in the ISA bitmap. The logical IDs start from
 * RISCV_ISA_EXT_BASE, which allows the 0-25 range to be reserved for single
 * letter extensions. The maximum, RISCV_ISA_EXT_MAX, is defined in order
 * to allocate the bitmap and may be increased when necessary.
 *
 * New extensions should just be added to the bottom, rather than added
 * alphabetically, in order to avoid unnecessary shuffling.
 */
#define RISCV_ISA_EXT_BASE  26

enum riscv_isa_ext_id {
    RISCV_ISA_EXT_ZICNTR = RISCV_ISA_EXT_BASE,
    RISCV_ISA_EXT_ZICSR,
    RISCV_ISA_EXT_ZIFENCEI,
    RISCV_ISA_EXT_ZIHINTPAUSE,
    RISCV_ISA_EXT_ZIHPM,
    RISCV_ISA_EXT_ZBB,
    RISCV_ISA_EXT_SMAIA,
    RISCV_ISA_EXT_SSAIA,
    RISCV_ISA_EXT_SMSTATEEN,
    RISCV_ISA_EXT_ID_MAX = RISCV_ISA_EXT_MAX,
};

void riscv_fill_hwcap(void);

bool riscv_isa_extension_available(const unsigned long *isa_bitmap, int bit);

static inline unsigned int cpu_nr_siblings(unsigned int cpu)
{
    return 1;
}

#endif /* __ASSEMBLY__ */

#endif /* ASM__RISCV__CPUFEATURE_H */

/*
 * Local variables:
 * mode: C
 * c-file-style: "BSD"
 * c-basic-offset: 4
 * indent-tabs-mode: nil
 * End:
 */
