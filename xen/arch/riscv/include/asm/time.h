/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef ASM__RISCV__TIME_H
#define ASM__RISCV__TIME_H

#include <xen/bug.h>
#include <xen/lib.h>

#include <asm/csr.h>

struct vcpu;

static inline void force_update_vcpu_system_time(struct vcpu *v)
{
    BUG_ON("unimplemented");
}

typedef unsigned long cycles_t;

static inline cycles_t get_cycles(void)
{
    return csr_read(CSR_TIME);
}

static inline s_time_t ticks_to_ns(uint64_t ticks)
{
    return muldiv64(ticks, SECONDS(1), 1000 * cpu_khz);
}

void preinit_xen_time(void);

#endif /* ASM__RISCV__TIME_H */

/*
 * Local variables:
 * mode: C
 * c-file-style: "BSD"
 * c-basic-offset: 4
 * indent-tabs-mode: nil
 * End:
 */
