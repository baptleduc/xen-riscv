/* SPDX-License-Identifier: GPL-2.0 */
/* Copyright (C) 2012 Regents of the University of California */

#ifndef _ASM_RISCV_BITOPS_H
#define _ASM_RISCV_BITOPS_H

#include <asm/system.h>

#define BITOP_BITS_PER_WORD BITS_PER_LONG

#define BITOP_TYPE
typedef uint64_t bitops_uint_t;

#include <asm-generic/bitops/bitops-bits.h>

#define __set_bit(n, p)      set_bit(n, p)
#define __clear_bit(n, p)    clear_bit(n, p)

/* Based on linux/arch/include/asm/bitops.h */

#if BITS_PER_LONG == 64
#define __AMO(op)   "amo" #op ".d"
#elif BITS_PER_LONG == 32
#define __AMO(op)   "amo" #op ".w"
#else
#error "Unexpected BITS_PER_LONG"
#endif

#define test_and_op_bit_ord(op, mod, nr, addr, ord)     \
({                                                      \
    unsigned long res, mask;                            \
    mask = BITOP_MASK(nr);                              \
    __asm__ __volatile__ (                              \
        __AMO(op) #ord " %0, %2, %1"                    \
        : "=r" (res), "+A" (addr[BITOP_WORD(nr)])       \
        : "r" (mod(mask))                               \
        : "memory");                                    \
    ((res & mask) != 0);                                \
})

#define __op_bit_ord(op, mod, nr, addr, ord)    \
    __asm__ __volatile__ (                      \
        __AMO(op) #ord " zero, %1, %0"          \
        : "+A" (addr[BITOP_WORD(nr)])           \
        : "r" (mod(BITOP_MASK(nr)))             \
        : "memory");

#define test_and_op_bit(op, mod, nr, addr)    \
    test_and_op_bit_ord(op, mod, nr, addr, .aqrl)
#define __op_bit(op, mod, nr, addr) \
    __op_bit_ord(op, mod, nr, addr, )

/* Bitmask modifiers */
#define NOP(x)    (x)
#define NOT(x)    (~(x))

/**
 * test_and_set_bit - Set a bit and return its old value
 * @nr: Bit to set
 * @addr: Address to count from
 */
static inline int test_and_set_bit(int nr, volatile void *p)
{
    volatile bitops_uint_t *addr = p;

    return test_and_op_bit(or, NOP, nr, addr);
}

/**
 * test_and_clear_bit - Clear a bit and return its old value
 * @nr: Bit to clear
 * @addr: Address to count from
 */
static inline int test_and_clear_bit(int nr, volatile void *p)
{
    volatile bitops_uint_t *addr = p;

    return test_and_op_bit(and, NOT, nr, addr);
}

/**
 * set_bit - Atomically set a bit in memory
 * @nr: the bit to set
 * @addr: the address to start counting from
 *
 * Note that @nr may be almost arbitrarily large; this function is not
 * restricted to acting on a single-word quantity.
 */
static inline void set_bit(int nr, volatile void *p)
{
    volatile bitops_uint_t *addr = p;

    __op_bit(or, NOP, nr, addr);
}

/**
 * clear_bit - Clears a bit in memory
 * @nr: Bit to clear
 * @addr: Address to start counting from
 */
static inline void clear_bit(int nr, volatile void *p)
{
    volatile bitops_uint_t *addr = p;

    __op_bit(and, NOT, nr, addr);
}

/**
 * test_and_change_bit - Toggle (change) a bit and return its old value
 * @nr: Bit to change
 * @addr: Address to count from
 *
 * This operation is atomic and cannot be reordered.
 * It also implies a memory barrier.
 */
static inline int test_and_change_bit(int nr, volatile unsigned long *addr)
{
	return test_and_op_bit(xor, NOP, nr, addr);
}

#undef test_and_op_bit
#undef __op_bit
#undef NOP
#undef NOT
#undef __AMO

#include <asm-generic/bitops/generic-non-atomic.h>

#define __test_and_set_bit generic___test_and_set_bit
#define __test_and_clear_bit generic___test_and_clear_bit
#define __test_and_change_bit generic___test_and_change_bit

#include <asm-generic/bitops/test-bit.h>

#endif /* _ASM_RISCV_BITOPS_H */

/*
 * Local variables:
 * mode: C
 * c-file-style: "BSD"
 * c-basic-offset: 4
 * indent-tabs-mode: nil
 * End:
 */
