/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * The file is based on Linux ( 6.4.0 ) header:
 *   include/asm-generic/bitops/generic-non-atomic.h
 * 
 * Only functions that can be reused in Xen were left; others were removed.
 * 
 * Also, the following changes were done:
 *  - it was updated the message inside #ifndef ... #endif.
 *  - __always_inline -> always_inline to be align with definition in
 *    xen/compiler.h.
 *  - update function prototypes from
 *    generic___test_and_*(unsigned long nr nr, volatile unsigned long *addr) to
 *    generic___test_and_*(unsigned long nr, volatile void *addr) to be
 *    consistent with other related macros/defines.
 *  - convert identations from tabs to spaces.
 *  - inside generic__test_and_* use 'bitops_uint_t' instead of 'unsigned long'
 *    to be generic.
 */

#ifndef __ASM_GENERIC_BITOPS_GENERIC_NON_ATOMIC_H
#define __ASM_GENERIC_BITOPS_GENERIC_NON_ATOMIC_H

#include <xen/compiler.h>

#include <asm-generic/bitops/bitops-bits.h>

#ifndef XEN_BITOPS_H
#error only <xen/bitops.h> can be included directly
#endif

/*
 * Generic definitions for bit operations, should not be used in regular code
 * directly.
 */

/**
 * generic___test_and_set_bit - Set a bit and return its old value
 * @nr: Bit to set
 * @addr: Address to count from
 *
 * This operation is non-atomic and can be reordered.
 * If two examples of this operation race, one can appear to succeed
 * but actually fail.  You must protect multiple accesses with a lock.
 */
static always_inline bool
generic___test_and_set_bit(unsigned long nr, volatile void *addr)
{
    bitops_uint_t mask = BITOP_MASK(nr);
    bitops_uint_t *p = ((bitops_uint_t *)addr) + BITOP_WORD(nr);
    bitops_uint_t old = *p;

    *p = old | mask;
    return (old & mask) != 0;
}

/**
 * generic___test_and_clear_bit - Clear a bit and return its old value
 * @nr: Bit to clear
 * @addr: Address to count from
 *
 * This operation is non-atomic and can be reordered.
 * If two examples of this operation race, one can appear to succeed
 * but actually fail.  You must protect multiple accesses with a lock.
 */
static always_inline bool
generic___test_and_clear_bit(bitops_uint_t nr, volatile void *addr)
{
    bitops_uint_t mask = BITOP_MASK(nr);
    bitops_uint_t *p = ((bitops_uint_t *)addr) + BITOP_WORD(nr);
    bitops_uint_t old = *p;

    *p = old & ~mask;
    return (old & mask) != 0;
}

/* WARNING: non atomic and it can be reordered! */
static always_inline bool
generic___test_and_change_bit(unsigned long nr, volatile void *addr)
{
    bitops_uint_t mask = BITOP_MASK(nr);
    bitops_uint_t *p = ((bitops_uint_t *)addr) + BITOP_WORD(nr);
    bitops_uint_t old = *p;

    *p = old ^ mask;
    return (old & mask) != 0;
}

#endif /* __ASM_GENERIC_BITOPS_GENERIC_NON_ATOMIC_H */
