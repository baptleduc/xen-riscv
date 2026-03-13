/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Copyright (C) 2015 Regents of the University of California
 */

#ifndef ASM__RISCV__CSR_H
#define ASM__RISCV__CSR_H

#include <xen/const.h>

#include <asm/asm.h>
#include <asm/extables.h>
#include <asm/riscv_encoding.h>

#ifndef __ASSEMBLER__

#define csr_read(csr)                                           \
({                                                              \
    register unsigned long __v;                                 \
    __asm__ __volatile__ ( "csrr %0, " __ASM_STR(csr)           \
                           : "=r" (__v)                         \
                           : : "memory" );                      \
    __v;                                                        \
})

#define csr_write(csr, val)                                     \
({                                                              \
    unsigned long __v = (unsigned long)(val);                   \
    __asm__ __volatile__ ( "csrw " __ASM_STR(csr) ", %0"        \
                           : /* no outputs */                   \
                           : "rK" (__v)                         \
                           : "memory" );                        \
})

#define csr_swap(csr, val)                                      \
({                                                              \
    unsigned long __v = (unsigned long)(val);                   \
    __asm__ __volatile__ ( "csrrw %0, " __ASM_STR(csr) ", %1"   \
                           : "=r" (__v)                         \
                           : "rK" (__v)                         \
                           : "memory" );                        \
    __v;                                                        \
})

#define csr_read_set(csr, val)                                  \
({                                                              \
    unsigned long __v = (unsigned long)(val);                   \
    __asm__ __volatile__ ( "csrrs %0, " __ASM_STR(csr) ", %1"   \
                           : "=r" (__v)                         \
                           : "rK" (__v)                         \
                           : "memory" );                        \
    __v;                                                        \
})

#define csr_set(csr, val)                                       \
({                                                              \
    unsigned long __v = (unsigned long)(val);                   \
    __asm__ __volatile__ ( "csrs " __ASM_STR(csr) ", %0"        \
                           : /* no outputs */                   \
                           : "rK" (__v)                         \
                           : "memory" );                        \
})

#define csr_read_clear(csr, val)                                \
({                                                              \
    unsigned long __v = (unsigned long)(val);                   \
    __asm__ __volatile__ ( "csrrc %0, " __ASM_STR(csr) ", %1"   \
                           : "=r" (__v)                         \
                           : "rK" (__v)                         \
                           : "memory" );                        \
    __v;                                                        \
})

#define csr_clear(csr, val)                                     \
({                                                              \
    unsigned long __v = (unsigned long)(val);                   \
    __asm__ __volatile__ ( "csrc " __ASM_STR(csr) ", %0"        \
                           : /* no outputs */                   \
                           : "rK" (__v)                         \
                           : "memory" );                        \
})

static always_inline bool csr_allowed_read(unsigned long csr,
                                           unsigned long *val)
{
    bool error = false;

    /*
     * Use "+" as a constraint instead of "=" to ensure the compiler passes the
     * initial value into the asm volatile block. Otherwise, if the instruction
     * (at label 1) faults, the variable 'error' may contain an undefined value
     * instead of 0.
     * If reading of CSR register was failed, we don't care about val, so "="
     * constraint could be used in asm volatile block to not force always init.
     * val argument before being passed to csr_allowed_read() functions.
     *
     * This avoids the need for an additional instruction inside the asm block
     * to explicitly initialize 'error' to 0 before executing the potentially
     * faulting instruction.
     */
    asm volatile (
        "1: csrr %[val], %[csr]\n"
        "   li %[err], 1\n"
        "2:\n"
        ASM_EXTABLE(1b, 2b)
        : [val] "=&r" (*val), [err] "+&r" (error)
        : [csr] "i" (csr)
        : "memory" );

    return error;
}

#endif /* __ASSEMBLER__ */

#endif /* ASM__RISCV__CSR_H */
