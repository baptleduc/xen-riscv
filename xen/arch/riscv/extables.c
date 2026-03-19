/* SPDX-License-Identifier: GPL-2.0-only */

#include <xen/init.h>
#include <xen/bsearch.h>
#include <xen/lib.h>
#include <xen/sort.h>
#include <xen/virtual_region.h>

#include <asm/csr.h>
#include <asm/extables.h>
#include <asm/processor.h>
#include <asm/traps.h>

#define EX_FIELD(ptr, field) ((unsigned long)&(ptr)->field + (ptr)->field)

static inline unsigned long ex_insn(const struct exception_table_entry *ex)
{
    return EX_FIELD(ex, insn);
}

static inline unsigned long ex_fixup(const struct exception_table_entry *ex)
{
    return EX_FIELD(ex, fixup);
}

static void __init cf_check swap_ex(void *a, void *b)
{
    struct exception_table_entry *x = a, *y = b, tmp;
    int delta = b - a;

    tmp = *x;
    x->insn = y->insn + delta;
    y->insn = tmp.insn - delta;

    x->fixup = y->fixup + delta;
    y->fixup = tmp.fixup - delta;

    x->type = y->type;
    y->type = tmp.type;

    x->data = y->data;
    y->data = tmp.data;
}

static int __init cf_check cmp_ex_sort(const void *a, const void *b)
{
    const unsigned long l = ex_insn(a);
    const unsigned long r = ex_insn(b);

    /* avoid overflow */
    return (l > r) - (l < r);
}

void __init sort_extable(void)
{
    sort(__start___ex_table,  __stop___ex_table - __start___ex_table,
         sizeof(struct exception_table_entry), cmp_ex_sort, swap_ex);
}

static int cf_check cmp_ex_search(const void *key, const void *elt)
{
    const unsigned long k = *(const unsigned long *)key;
    const unsigned long insn = ex_insn(elt);

    /* avoid overflow */
    return (k > insn) - (k < insn);
}

static bool ex_handler_fixup(const struct exception_table_entry *ex,
			                 struct cpu_user_regs *regs)
{
	regs->sepc = ex_fixup(ex);

	return true;
}

static inline unsigned long regs_get_gpr(struct cpu_user_regs *regs, unsigned int offset)
{
    if ( unlikely(!offset || (offset > MAX_REG_OFFSET)) )
        return 0;

    return *(unsigned long *)((unsigned long)regs + offset);
}

static bool ex_handler_trap_info(const struct exception_table_entry *ex,
                                 struct cpu_user_regs *regs)
{
    struct trap_info *trap_info =
        (struct trap_info *)regs_get_gpr(regs, ex->data * sizeof(unsigned long));

    BUG_ON(!trap_info);

    trap_info->sepc = csr_read(CSR_SEPC);
    trap_info->scause = csr_read(CSR_SCAUSE);
    trap_info->stval = csr_read(CSR_STVAL);

    regs->sepc = ex_fixup(ex);

    return true;
}

bool fixup_exception(struct cpu_user_regs *regs)
{
    unsigned long pc = regs->sepc;
    const struct virtual_region *region = find_text_region(pc);
    const struct exception_table_entry *ex;

    if ( !region || !region->ex )
        return false;

    ex = bsearch(&pc, region->ex, region->ex_end - region->ex,
                 sizeof(struct exception_table_entry), cmp_ex_search);

    if ( !ex )
        return false;

    switch (ex->type)
    {
    case EX_TYPE_FIXUP:
        return ex_handler_fixup(ex, regs);

    case EX_TYPE_TRAP_INFO:
        return ex_handler_trap_info(ex, regs);

    default:
        printk("type(%d) isn't supported\n", ex->type);

        return false;
    }

    ASSERT_UNREACHABLE();
}
