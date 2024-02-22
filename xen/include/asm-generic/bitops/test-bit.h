/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _ASM_GENERIC_BITOPS_TESTBIT_H_
#define _ASM_GENERIC_BITOPS_TESTBIT_H_

#include <asm-generic/bitops/bitops-bits.h>

/**
 * test_bit - Determine whether a bit is set
 * @nr: bit number to test
 * @addr: Address to start counting from
 */
static inline int test_bit(int nr, const volatile void *addr)
{
    const volatile bitops_uint_t *p = addr;
    return 1 & (p[BITOP_WORD(nr)] >> (nr & (BITOP_BITS_PER_WORD - 1)));
}

#endif /* _ASM_GENERIC_BITOPS_TESTBIT_H_ */
