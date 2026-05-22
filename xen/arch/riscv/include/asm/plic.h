/* SPDX-License-Identifier: GPL-2.0 */
#ifndef ASM__RISCV__PLIC_H
#define ASM__RISCV__PLIC_H

/*
 * Arbitrary cap on claim/complete cycles per interrupt to avoid infinite
 * loops in PLIC irq handler.
 */
#define PLIC_MAX_CLAIMS 32

/*
 * The PLIC consists of memory-mapped control registers, with a memory map as
 * follows:
 *
 * base + 0x000000: Reserved (interrupt source 0 does not exist)
 * base + 0x000004: Interrupt source 1 priority
 * base + 0x000008: Interrupt source 2 priority
 * ...
 * base + 0x000FFC: Interrupt source 1023 priority
 * base + 0x001000: Pending 0
 * base + 0x001FFF: Pending
 * base + 0x002000: Enable bits for sources 0-31 on context 0
 * base + 0x002004: Enable bits for sources 32-63 on context 0
 * ...
 * base + 0x0020FC: Enable bits for sources 992-1023 on context 0
 * base + 0x002080: Enable bits for sources 0-31 on context 1
 * ...
 * base + 0x002100: Enable bits for sources 0-31 on context 2
 * ...
 * base + 0x1F1F80: Enable bits for sources 992-1023 on context 15871
 * base + 0x1F1F84: Reserved
 * ...              (higher context IDs would fit here, but wouldn't fit
 *                   inside the per-context priority vector)
 * base + 0x1FFFFC: Reserved
 * base + 0x200000: Priority threshold for context 0
 * base + 0x200004: Claim/complete for context 0
 * base + 0x200008: Reserved
 * ...
 * base + 0x200FFC: Reserved
 * base + 0x201000: Priority threshold for context 1
 * base + 0x201004: Claim/complete for context 1
 * ...
 * base + 0xFFE000: Priority threshold for context 15871
 * base + 0xFFE004: Claim/complete for context 15871
 * base + 0xFFE008: Reserved
 * ...
 * base + 0xFFFFFC: Reserved
 */

/* Each interrupt source has a priority register associated with it */
#define PRIORITY_BASE       0
#define PRIORITY_PER_ID     4

/* Pending bits region: one bit per interrupt source, packed into 32-bit words */
#define PENDING_BASE        0x1000

/*
 * Each hart context has a vector of interupt enable bits associated with it.
 * There's one bit for each interrupt source.
 */
#define ENABLE_BASE         0x2000
#define ENABLE_PER_HART     0x80
#define ENABLE_PER_HART_SHIFT   ilog2(ENABLE_PER_HART)

/*
 * Each hart context has a set of control registers associated with it.  Right
 * now there's only two: a source priority threshold over which the hart will
 * take an interrupt, and a register to claim interrupts.
 */
#define CONTEXT_BASE        0x200000
#define CONTEXT_PER_HART    0x1000

#define CONTEXT_THRESHOLD   0
#define CONTEXT_CLAIM       4

/* Shift to convert a byte offset into a uint32_t word index */
#define PLIC_WORD_SHIFT     ilog2(sizeof(uint32_t))

/*
 * TODO: there is a special macros introduced for the cases where
 *       sizeof(some_type) * BITS_PER_BYTE are used. But in different PR.
 *       Re-use that macros when the PR will be merged.
 */
/* Number of interrupt sources per enable register word */
#define PLIC_IRQS_PER_WORD      (sizeof(uint32_t) * BITS_PER_BYTE)

/* Shift to convert an IRQ number into a uint32_t word index */
#define PLIC_IRQ_WORD_SHIFT     ilog2(PLIC_IRQS_PER_WORD)

/* Word index and bit mask for an IRQ within a 32-bit enable/pending field */
#define PLIC_IRQ_WORD(irq)  ((irq) >> PLIC_IRQ_WORD_SHIFT)
#define PLIC_IRQ_MASK(irq)  BIT((irq) % PLIC_IRQS_PER_WORD, U)

#define PLIC_MAX_DEVICES    1024

#define PLIC_SIZE(num_cntxt) \
    (CONTEXT_BASE + (num_cntxt) * CONTEXT_PER_HART)

#endif /* ASM__RISCV__PLIC_H */
