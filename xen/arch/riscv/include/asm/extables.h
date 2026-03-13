/* SPDX-License-Identifier: GPL-2.0-only */

#ifndef ASM__RISCV__ASM_EXTABLES_H
#define ASM__RISCV__ASM_EXTABLES_H

#ifdef __ASSEMBLER__

#define ASM_EXTABLE(insn, fixup)    \
    .pushsection .ex_table, "a";    \
    .balign     4;                  \
    .long		((insn) - .);       \
    .long		((fixup) - .);      \
    .popsection;
.endm

#else /* __ASSEMBLER__ */

#include <xen/bug.h>
#include <xen/stringify.h>

struct cpu_user_regs;

#define ASM_EXTABLE(insn, fixup)        \
    ".pushsection .ex_table, \"a\"\n"   \
    ".balign    4\n"                    \
    ".long      ((" #insn ") - .)\n"     \
    ".long      ((" #fixup ") - .)\n"    \
    ".popsection\n"

/*
 * The exception table consists of pairs of relative offsets: the first
 * is the relative offset to an instruction that is allowed to fault,
 * and the second is the relative offset at which the program should
 * continue. No registers are modified, so it is entirely up to the
 * continuation code to figure out what to do.
 *
 * All the routines below use bits of fixup code that are out of line
 * with the main instruction path.  This means when everything is well,
 * we don't even have to jump over them.  Further, they do not intrude
 * on our cache or tlb entries.
 */
struct exception_table_entry {
	int32_t insn, fixup;
};

extern struct exception_table_entry __start___ex_table[];
extern struct exception_table_entry __stop___ex_table[];

#ifdef CONFIG_HAS_EX_TABLE

void sort_extable(void);
bool fixup_exception(struct cpu_user_regs *regs);

#else /* CONFIG_HAS_EX_TABLE */

static inline void sort_extable(void)
{
    printk("%s: We don't support .ex_table\n", __func__);
}

static inline bool fixup_exception(struct cpu_user_regs *regs)
{
    dprintk("%s: We don't support .ex_table\n", __func__);

    return false;
}

#endif /* CONFIG_HAS_EX_TABLE */

#endif /* __ASSEMBLY__ */

#endif /* ASM__RISCV__ASM_EXTABLES_H */
