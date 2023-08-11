/*
 * xen/arch/riscv/aplic.c
 *
 * Virtual RISC-V Advanced Platform-Level Interrupt Controller support
 *
 * Copyright (c) 2023 Microchip.
 *
 */

#include <xen/types.h>
#include <xen/sched.h>

#include <asm/vaplic.h>
#include <asm/aplic.h>
#include <asm/imsic.h>
#include <asm/setup.h>

bool vaplic_is_access(struct vcpu *vcpu, unsigned long addr) {
    struct vaplic *vaplic = to_vaplic(vcpu->arch.vgic);
    struct aplic_priv *priv = vaplic->base.info->private;
    return priv->paddr_start <= addr && addr < priv->paddr_end;
}

int vaplic_emulate_load(struct vcpu *vcpu, unsigned long addr, uint32_t *out) {
    struct vaplic *vaplic = to_vaplic(vcpu->arch.vgic);
    struct aplic_priv *priv = vaplic->base.info->private;
    *out = APLIC_REG_GET(priv->regs, addr - priv->paddr_start);
    return 0;
}

int vaplic_emulate_store(struct vcpu *vcpu, unsigned long addr, uint32_t value) {
    struct vaplic *vaplic = to_vaplic(vcpu->arch.vgic);
    struct aplic_priv *priv = vaplic->base.info->private;
    unsigned long offset = addr & APLIC_REG_OFFSET_MASK;

    if( offset >= APLIC_TARGET_BASE && offset <= APLIC_TARGET_LAST) {
        value &= APLIC_TARGET_EIID_MASK;
        value |= (vaplic->guest_file << APLIC_TARGET_GUEST_IDX_SHIFT) | 
                (vcpu->processor << APLIC_TARGET_HART_IDX_SHIFT);
    }

    APLIC_REG_SET(priv->regs, addr - priv->paddr_start, value);
    return 0;
}

struct vaplic* vaplic_alloc(struct vcpu *vcpu)
{
    struct vaplic *v;

    v = xzalloc(struct vaplic);
    if ( !v )
        return NULL;

    v->base.emulate_load = vaplic_emulate_load;
    v->base.emulate_store = vaplic_emulate_store;
    v->base.is_access = vaplic_is_access;
    v->guest_file = imsic_guest_file_alloc(vcpu->domain->domain_id);
    vcpu->arch.hstatus = (vcpu->arch.hstatus & ~HSTATUS_VGEIN ) |
                         (v->guest_file << HSTATUS_VGEIN_SHIFT);
    printk(XENLOG_INFO "Assigns guest interrupts file %d for domain %u\n", 
        v->guest_file, vcpu->domain->domain_id);
    return v;
}

void vaplic_free(struct vaplic *v) {
    imsic_guest_file_free(v->guest_file);
    xfree(v);
}
