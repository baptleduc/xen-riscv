/* SPDX-License-Identifier: GPL-2.0-or-later */

#ifndef RISCV_EMULATE_H
#define RISCV_EMULATE_H

struct cpu_user_regs;
struct vcpu;

/*
 * Describes an in-hypervisor CSR emulation handler. @base and @count define a
 * contiguous range of CSR numbers [base, base+count) handled by @func.
 *
 * @func semantics:
 *   val     - out: current CSR value, to be returned in guest rd. NULL for a
 *             write-only access (CSRRW/CSRRWI with rd == x0), in which case
 *             the handler must not read the CSR at all, so that no read side
 *             effect occurs. wr_mask is all-ones then, hence the old value
 *             isn't needed for the write either.
 *   new_val - value to write (after masking)
 *   wr_mask - which bits of the CSR to update; 0 means read-only access
 *
 * Return 0 on success, negative errno on error (delivers illegal-insn trap).
 */
struct csr_func {
    unsigned int base;
    unsigned int count;
    int (*func)(struct vcpu *v, unsigned int csr_num, unsigned long *val,
                unsigned long new_val, unsigned long wr_mask);
};

void handle_guest_page_fault(struct cpu_user_regs *regs, unsigned long cause);

int handle_virt_instruction_fault(struct vcpu *v);

#endif /* RISCV_EMULATE_H */
