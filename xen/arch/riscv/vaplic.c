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
    unsigned long offset = addr & APLIC_REG_OFFSET_MASK;

    switch(offset) {
        case APLIC_DOMAINCFG:
            *out = vaplic->regs.domaincfg;
            return 0;

        case APLIC_SMSICFGADDR:
            *out = vaplic->regs.smsiaddrcfg;
            return 0;

        case APLIC_SMSICFGADDRH:
            *out = vaplic->regs.smsiaddrcfgh;
            return 0;

        case APLIC_SETIPNUM:
        case APLIC_CLRIPNUM:
        case APLIC_SETIENUM:
            *out = 0;
            return 0;

        case APLIC_SETIP_BASE ... APLIC_SETIP_LAST:
           *out = APLIC_REG_GET(priv->regs, addr - priv->paddr_start)
                    & vaplic->auth_irq_bmp[offset - APLIC_SETIP_BASE];
            break;

        case APLIC_CLRIP_BASE ... APLIC_CLRIP_LAST:
           *out = APLIC_REG_GET(priv->regs, addr - priv->paddr_start)
                    & vaplic->auth_irq_bmp[offset - APLIC_CLRIP_BASE];
            break;

        case APLIC_SETIE_BASE ... APLIC_SETIE_LAST:
           *out = APLIC_REG_GET(priv->regs, addr - priv->paddr_start)
                    & vaplic->auth_irq_bmp[offset - APLIC_SETIE_BASE];
            break;

        case APLIC_CLRIE_BASE ... APLIC_CLRIE_LAST:
           *out = APLIC_REG_GET(priv->regs, addr - priv->paddr_start)
                    & vaplic->auth_irq_bmp[offset - APLIC_CLRIE_BASE];
            break;

        case APLIC_TARGET_BASE ... APLIC_TARGET_LAST:
           *out = APLIC_REG_GET(priv->regs, addr - priv->paddr_start)
                    & vaplic->auth_irq_bmp[offset - APLIC_CLRIE_BASE];
            break;

    }
    *out = APLIC_REG_GET(priv->regs, addr - priv->paddr_start);
    return 0;
}

int vaplic_emulate_store(struct vcpu *vcpu, unsigned long addr, uint32_t value) {
    uint32_t tmp_val, tmp;
    uint32_t index, shift;
    struct vaplic *vaplic = to_vaplic(vcpu->arch.vgic);
    struct aplic_priv *priv = vaplic->base.info->private;
    uint32_t offset = addr & APLIC_REG_OFFSET_MASK;
    unsigned long aplic_addr = addr - priv->paddr_start;

    tmp = value;
    switch(offset) {
        case APLIC_SETIP_BASE ... APLIC_SETIP_LAST:
            index = (offset - APLIC_SETIP_LAST) / 4;
            tmp_val = APLIC_REG_GET(priv->regs, aplic_addr) & ~vaplic->auth_irq_bmp[index];
            value &= vaplic->auth_irq_bmp[index];
            value |= tmp_val;
            break;

        case APLIC_CLRIP_BASE ... APLIC_CLRIP_LAST:
            index = (offset - APLIC_CLRIP_BASE) / 4;
            tmp_val = APLIC_REG_GET(priv->regs, aplic_addr) & ~vaplic->auth_irq_bmp[index];
            value &= vaplic->auth_irq_bmp[index];
            value |= tmp_val;
            break;

        case APLIC_SETIE_BASE ... APLIC_SETIE_LAST:
            index = (offset - APLIC_SETIE_BASE) / 4;
            tmp_val = APLIC_REG_GET(priv->regs, aplic_addr) & ~vaplic->auth_irq_bmp[index];
            value &= vaplic->auth_irq_bmp[index];
            value |= tmp_val;
            break;

        case APLIC_CLRIE_BASE ... APLIC_CLRIE_LAST:
            index = (offset - APLIC_CLRIE_BASE) / 4;
            tmp_val = APLIC_REG_GET(priv->regs, aplic_addr) & ~vaplic->auth_irq_bmp[index];
            value &= vaplic->auth_irq_bmp[index];
            value |= tmp_val;
            break;

        case APLIC_SOURCECFG_BASE ... APLIC_SOURCECFG_LAST:
            index = (offset - APLIC_DOMAINCFG) / 128;
            shift = (((offset - APLIC_DOMAINCFG) / 4) % 32);
            if(vaplic->auth_irq_bmp[index] & (1 << shift)) {
                break;
            } else {
                /* interrupt not enabled, ignore it */
                return 0;
            }
            break;

        case APLIC_TARGET_BASE ... APLIC_TARGET_LAST:
            index = (offset - APLIC_GENMSI) / 4;
            if(!(vaplic->auth_irq_bmp[index / 32] & (1 << index))) {
                /* interrupt not enabled, ignore it */
                return 0;
            }
            value &= APLIC_TARGET_EIID_MASK;
            value |= vaplic->guest_file << APLIC_TARGET_GUEST_IDX_SHIFT;
            value |= vcpu->processor << APLIC_TARGET_HART_IDX_SHIFT;
            // printk("@@@@ addr=%lx guest=%u cpu=%u idx=%u val=%x\n", addr, vaplic->guest_file, vcpu->processor, index, value);
            break;

        case APLIC_SETIPNUM:
        case APLIC_CLRIPNUM:
        case APLIC_SETIENUM:
            if (vaplic->auth_irq_bmp[value / 32] & (1 << (value % 32))) {
                break;
            }
            return 0;

        case APLIC_DOMAINCFG:
            /* nothing to do, domaincfg is set by aplic during initialization */
            vaplic->regs.domaincfg = value;
            return 0;

        case APLIC_SMSICFGADDR:
            vaplic->regs.smsiaddrcfg = value;
            return 0;

        case APLIC_SMSICFGADDRH:
            vaplic->regs.smsiaddrcfgh = value;
            return 0;
    }
    APLIC_REG_SET(priv->regs, aplic_addr, value);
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
    v->auth_irq_bmp = vcpu->domain->arch.auth_irq_bmp;
    vcpu->arch.hstatus = (vcpu->arch.hstatus & ~HSTATUS_VGEIN ) |
                         (v->guest_file << HSTATUS_VGEIN_SHIFT);
    printk(XENLOG_INFO "Assigns guest interrupts file %d for domain %u (%lx)\n", 
        v->guest_file, vcpu->domain->domain_id, vcpu->arch.hstatus);
    return v;
}

void vaplic_free(struct vaplic *v) {
    imsic_guest_file_free(v->guest_file);
    xfree(v);
}
