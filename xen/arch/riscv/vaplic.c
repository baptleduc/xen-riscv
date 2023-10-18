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

#define IMSIC_REG_GET(addr) (*(uint32_t *)((uint64_t)addr))
#define IMSIC_REG_SET(addr, value) ((*(uint32_t *)((uint64_t)addr) = value))
#define IS_SETIPNUM_LE_ACCESS(addr) ((addr % IMSIC_MMIO_PAGE_SZ) == IMSIC_MMIO_SETIPNUM_LE)

static int vaplic_imsic_emulate_store(struct vcpu *vcpu, unsigned long addr, uint32_t value) {
    const struct imsic_config *imsic = imsic_get_config();
    struct vaplic *vaplic = to_vaplic(vcpu->arch.vgic);
    unsigned long offset = addr - imsic->paddr_start;

    if (IS_SETIPNUM_LE_ACCESS(addr)) {
        uint64_t hart_id = offset/IMSIC_MMIO_PAGE_SZ;
        paddr_t msi_addr = imsic->vaddr_start + (hart_id << IMSIC_D) + ((uint64_t)vaplic->guest_file_id << IMSIC_MMIO_PAGE_SHIFT);
        IMSIC_REG_SET(msi_addr, value);
    } else {
        panic("IMSIC store access not implemented, addr=%lx val=%u guestid=%u\n", addr, value, vaplic->guest_file_id);
    }

    return 0;
}

int vaplic_is_access(struct vcpu *vcpu, unsigned long addr) {
    struct vaplic *vaplic = to_vaplic(vcpu->arch.vgic);
    struct aplic_priv *priv = vaplic->base.info->private;

    /* check if it is an APLIC access */
    if(priv->paddr_start <= addr && addr < priv->paddr_end) {
        return 1;
    } 
    /* check if it is an IMSIC access */
    if(priv->imsic_cfg->paddr_start <= addr && addr < priv->imsic_cfg->paddr_end) {
        return 2;
    }
    return 0;
}

int vaplic_emulate_load(struct vcpu *vcpu, int type, unsigned long addr, uint32_t *out) {
    struct vaplic *vaplic = to_vaplic(vcpu->arch.vgic);
    struct aplic_priv *priv = vaplic->base.info->private;
    unsigned long offset = addr & APLIC_REG_OFFSET_MASK;

    if (type == 2) {
        /* imsic access */
        panic("panic in vaplic_emulate_load\n");
    }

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

int vaplic_emulate_store(struct vcpu *vcpu, int type, unsigned long addr, uint32_t value) {
    uint32_t tmp_val;
    uint32_t index, shift;
    struct vaplic *vaplic = to_vaplic(vcpu->arch.vgic);
    struct aplic_priv *priv = vaplic->base.info->private;
    uint32_t offset = addr & APLIC_REG_OFFSET_MASK;
    unsigned long aplic_addr = addr - priv->paddr_start;

    if (type == 2) {
        /* imsic access */
        return vaplic_imsic_emulate_store(vcpu, addr, value);
    }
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
            value |= vaplic->guest_file_id << APLIC_TARGET_GUEST_IDX_SHIFT;
            value |= vcpu->processor << APLIC_TARGET_HART_IDX_SHIFT;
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
    v->auth_irq_bmp = vcpu->domain->arch.auth_irq_bmp;

    if ( vcpu->domain->domain_id != DOMID_IDLE ) {
        v->guest_file_id = imsic_get_guest_interrupt_file(vcpu->domain);
        if(v->guest_file_id > 0) {
            vcpu->arch.hgeie = 1 << v->guest_file_id;
            vcpu->arch.hstatus |= v->guest_file_id << HSTATUS_VGEIN_SHIFT;
            printk(XENLOG_INFO "assigns guest interrupts file %d for domain %u and vcpu %u\n", 
                v->guest_file_id, vcpu->domain->domain_id, vcpu->vcpu_id);
        } else {
            printk(XENLOG_ERR "unable to get guest interrupts file for domain %u and vpcu %u\n", 
                vcpu->domain->domain_id, vcpu->vcpu_id);
        }
    }
    return v;
}

void vaplic_free(struct vaplic *v) {
    xfree(v);
}
