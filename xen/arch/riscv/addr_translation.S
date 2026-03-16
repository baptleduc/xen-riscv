#include <asm/riscv_encoding.h>
#include <asm/asm.h>

.macro add_extable lbl
.pushsection .extable, "a"     /* Start .extable section */
.balign      8                 /* Align to 8 bytes */
.quad        \lbl              /* faulting instruction address — fixup target in t0 */
.popsection                    /* End section */
.endm

.section .text

/*
 * size_t _copy_to(uint64_t dest, const void *src, size_t len)
 *
 * a0 - dest
 * a1 - src
 * a2 - len
 *
 */
.global _copy_to
_copy_to:
    la    t0, _ret_from_copy      /* Load address of return label */
    mv    t2, zero                /* Initialize counter to zero */
    csrr  t4, CSR_VSSTATUS         /* Save VSSTATUS */
    li    t5, SSTATUS_SUM
    csrs  CSR_VSSTATUS, t5        /* Set vsstatus.SUM: allow VS-mode (SPVP=1) to access guest user pages (PTE.U=1) */
1:
    beq   t2, a2, _ret_from_copy  /* Check if all bytes are copied */
    lb    t3, (a1)                /* Load byte from Xen src */
2:
    hsv.b t3, (a0)                /* Hypervisor store to guest VA (VS-stage translated) */
    add_extable 2b                /* Add exception table for this location */
    addi  a0, a0, 1               /* Increment destination pointer */
    addi  a1, a1, 1               /* Increment source pointer */
    addi  t2, t2, 1               /* Increment byte counter */
    j     1b                      /* Loop back if not done */

/*
 * size_t _copy_from(void *dest, uint64_t src, size_t len)
 *
 * a0 - dest
 * a1 - src
 * a2 - len
 *
 */
.global _copy_from
_copy_from:
    la    t0, _ret_from_copy
    mv    t2, zero
    csrr  t4, CSR_VSSTATUS         /* Save VSSTATUS */
    li    t5, SSTATUS_SUM
    csrs  CSR_VSSTATUS, t5        /* Set vsstatus.SUM: allow VS-mode (SPVP=1) to access guest user pages (PTE.U=1) */
1:
    beq   t2, a2, _ret_from_copy
2:
    hlv.b t3, (a1)               /* Hypervisor load from guest VA (VS-stage translated) */
    add_extable 2b
    sb    t3, (a0)              /* Store byte to Xen dest */
    addi  a0, a0, 1
    addi  a1, a1, 1
    addi  t2, t2, 1
    j     1b

/*
 * Common return path for _copy_to and _copy_from.
 * Also reached via extable fixup on fault — VSSTATUS must be
 * restored here to cover all exit paths including faulting ones.
 */
_ret_from_copy:
    csrw  CSR_VSSTATUS, t4        /* Restore VSSTATUS */
    mv    a0, t2                  /* Return number of bytes copied */
    ret
