/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef RISCV_REGS_H
#define RISCV_REGS_H

#ifndef __ASSEMBLER__

#include <xen/bug.h>
#include <xen/nospec.h>
#include <xen/types.h>

#include <asm/gpr-num.h>
#include <asm/processor.h>
#include <asm/riscv_encoding.h>

#define hyp_mode(r)     (0)

static inline bool guest_mode(const struct cpu_user_regs *r)
{
    return r->hstatus & HSTATUS_SPV;
}

/*
 * Resolve an architectural register number to where its value is saved in
 * @regs. Relies on x0..x31 being laid out as an array anchored at ->zero; see
 * the comment in struct cpu_user_regs.
 */
static inline unsigned long *regs_gpr_ptr(struct cpu_user_regs *regs,
                                          unsigned int reg)
{
#define GPR_BIT(num, name) BIT(num, ULL)

    /* GPR_LIST() has to cover all architectural GPRs. */
    BUILD_BUG_ON((GPR_LIST(GPR_BIT, |)) != BIT(NR_GPRS, ULL) - 1);

#undef GPR_BIT

#define CHECK_GPR_INDEX(num, name)                          \
    BUILD_BUG_ON(offsetof(struct cpu_user_regs, name) !=    \
                 offsetof(struct cpu_user_regs, zero) +     \
                 (num) * sizeof(unsigned long))

    /* Enforce the layout documented in struct cpu_user_regs. */
    GPR_LIST(CHECK_GPR_INDEX, ;);

#undef CHECK_GPR_INDEX

    ASSERT(reg < NR_GPRS);

    /*
     * Not a speculation concern, but a convenient way to keep the access in
     * bounds in release builds, where the assertion above is compiled out.
     */
    return &regs->zero + array_index_nospec(reg, NR_GPRS);
}

#endif /* __ASSEMBLER__ */

#endif /* RISCV_REGS_H */

/*
 * Local variables:
 * mode: C
 * c-file-style: "BSD"
 * c-basic-offset: 4
 * indent-tabs-mode: nil
 * End:
 */
