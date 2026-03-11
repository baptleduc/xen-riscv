#ifndef _RISCV_GUEST_ATOMICS_H
#define _RISCV_GUEST_ATOMICS_H

#include <asm/bitops.h>
#include <xen/sched.h>

/*
 * RISC-V uses AMO (Atomic Memory Operations) instructions which are
 * non-failable: they always succeed atomically in a single instruction.
 * There is no load-exclusive/store-exclusive retry loop like on ARM, so
 * no timeout mechanism or domain_pause fallback is needed.
 */

#define guest_testop(name)                                                  \
static inline int guest_##name(struct domain *d, int nr, volatile void *p)  \
{                                                                           \
    (void)d;                                                                \
    return name(nr, p);                                                     \
}

#define guest_bitop(name)                                                   \
static inline void guest_##name(struct domain *d, int nr, volatile void *p) \
{                                                                           \
    (void)d;                                                                \
    name(nr, p);                                                            \
}

guest_bitop(set_bit)
guest_bitop(clear_bit)
// guest_bitop(change_bit)

#undef guest_bitop

guest_testop(test_and_set_bit)
guest_testop(test_and_clear_bit)
// guest_testop(test_and_change_bit)

#undef guest_testop


#define guest_test_bit(d, nr, p) ((void)(d), test_bit(nr, p))

#endif /* _RISCV_GUEST_ATOMICS_H */
/*
 * Local variables:
 * mode: C
 * c-file-style: "BSD"
 * c-basic-offset: 4
 * indent-tabs-mode: nil
 * End:
 */
