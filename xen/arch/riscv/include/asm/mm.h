#ifndef _ASM_RISCV_MM_H
#define _ASM_RISCV_MM_H

void setup_initial_pagetables(void);

void enable_mmu(void);
void cont_after_mmu_is_enabled(void);

#endif /* _ASM_RISCV_MM_H */
