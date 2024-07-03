/* SPDX-License-Identifier: MIT */
/*
 * xen/arch/riscv/vaplic.c
 *
 * Virtual RISC-V Advanced Platform-Level Interrupt Controller support
 *
 * Copyright (c) 2024 Microchip.
 *
 */

#include <xen/sched.h>
#include <xen/types.h>

#include <asm/aplic.h>
#include <asm/imsic.h>
#include <asm/setup.h>
#include <asm/vaplic.h>

#define IMSIC_REG_GET(addr) (*(uint32_t *)((uint64_t)addr))
#define IMSIC_REG_SET(addr, value) ((*(uint32_t *)((uint64_t)addr) = value))
#define IS_SETIPNUM_LE_ACCESS(addr) ((addr % IMSIC_MMIO_PAGE_SZ) == IMSIC_MMIO_SETIPNUM_LE)

struct vaplic_target_type
{
    unsigned long aplic_addr;
    uint32_t value;
};

struct vaplic_target_type vaplic_targets[10] = {0};

// __attribute__((optimize("O0")))
static void vaplic_update_target(const struct imsic_config *imsic,
                                 int guest_id, unsigned long hart_id,
                                 uint32_t *value)
{
    unsigned long group_index;
    uint32_t hhxw = imsic->group_index_bits;
    uint32_t lhxw = imsic->hart_index_bits;
    uint32_t hhxs = imsic->group_index_shift - IMSIC_MMIO_PAGE_SHIFT * 2;
    unsigned long base_ppn = imsic->msi[hart_id].base_addr >> IMSIC_MMIO_PAGE_SHIFT;

    group_index = (base_ppn >> (hhxs + 12)) & (BIT(hhxw, UL) - 1);

    printk("%s: hart_id(%lx), guest_id(%d)\n", __func__, hart_id, guest_id);

    *value &= APLIC_TARGET_EIID_MASK;
    *value |= guest_id << APLIC_TARGET_GUEST_IDX_SHIFT;
    *value |= hart_id << APLIC_TARGET_HART_IDX_SHIFT;
    *value |= group_index << (lhxw + APLIC_TARGET_HART_IDX_SHIFT);
}

int vaplic_is_access(struct vcpu *vcpu, unsigned long addr)
{
    struct vaplic *vaplic = to_vaplic(vcpu->domain->arch.vgic);
    struct aplic_priv *priv = vaplic->base.info->private;

    /* check if it is an APLIC access */
    if ( priv->paddr_start <= addr && addr < priv->paddr_end )
        return 1;

    return 0;
}

int vaplic_emulate_load(struct vcpu *vcpu, unsigned long addr, uint32_t *out)
{
    struct vaplic *vaplic = to_vaplic(vcpu->domain->arch.vgic);
    struct aplic_priv *priv = vaplic->base.info->private;
    unsigned long offset = addr & APLIC_REG_OFFSET_MASK;

    switch ( offset )
    {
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

void vaplic_dm_update_target(unsigned long hart_id, uint32_t *iprio)
{
    *iprio &= APLIC_TARGET_IPRIO_MASK;
    *iprio |= hart_id << APLIC_TARGET_HART_IDX_SHIFT;
}

// __attribute__((optimize("O0")))
int vaplic_emulate_store(struct vcpu *vcpu, unsigned long addr, uint32_t value)
{
    uint32_t tmp_val;
    uint32_t index, shift;
    struct vcpu *target_vcpu = vcpu;
    struct vaplic *vaplic = to_vaplic(vcpu->domain->arch.vgic);
    struct aplic_priv *priv = vaplic->base.info->private;
    uint32_t offset = addr & APLIC_REG_OFFSET_MASK;
    unsigned long aplic_addr = addr - priv->paddr_start;
    static int ii = 0;
    struct vaplic_target_type tmp;

    switch ( offset )
    {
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

        /* TODO: why do we need such if/else???? Can't we just invert statement and drop break? */
        if ( vaplic->auth_irq_bmp[index] & (1 << shift) )
            break;
        else
            /* interrupt not enabled, ignore it */
            return 0;

        break;

    case APLIC_TARGET_BASE ... APLIC_TARGET_LAST:
        index = (offset - APLIC_GENMSI) / 4;

        if ( !(vaplic->auth_irq_bmp[index / 32] & (1 << index)) )
            /* interrupt not enabled, ignore it */
            return 0;

        for ( int idx = 0; idx < vcpu->domain->max_vcpus; idx++ )
        {
            if ( vcpu->domain->vcpu[idx]->vcpu_id == (value) >> APLIC_TARGET_HART_IDX_SHIFT )
            {
                target_vcpu = vcpu->domain->vcpu[idx];
                break;
            }
        }

        printk("@@@ AAAA %p-%p\n", vaplic, &vaplic->regs.domaincfg);

        if ( !(vaplic->regs.domaincfg & APLIC_DOMAINCFG_DM) )
        {
            printk("%s: b @@@@ %x\n", __func__, value);
            vaplic_dm_update_target(cpu_physical_id(target_vcpu->processor),
                                    &value);
        }
        else
            vaplic_update_target(
                priv->imsic_cfg,
                target_vcpu->arch.vsfile_hgei,
                cpu_physical_id(target_vcpu->processor),
                &value);


        tmp.aplic_addr = aplic_addr;
        tmp.value = value;

        vaplic_targets[ii] = tmp;
        ii++;

        break;

    case APLIC_SETIPNUM:
    case APLIC_CLRIPNUM:
    case APLIC_SETIENUM:
        if ( vaplic->auth_irq_bmp[value / 32] & (1 << (value % 32)) )
            break;

        return 0;

    case APLIC_DOMAINCFG:
        /* nothing to do, domaincfg is set by aplic during initialization */
        // printk(" a @@@@ %x\n",value);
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

void vaplic_update_target2(unsigned long vsfile_hgei)
{
    struct vaplic *vaplic = to_vaplic(current->domain->arch.vgic); // ???
    struct aplic_priv *priv = vaplic->base.info->private;

    for ( uint32_t i = 0; i < 10; i++ )
    {
        if ( !vaplic_targets[i].aplic_addr )
            break;

        // if ( f )
        // {
        //     printk("%s: vaplic_addr(0x%lx) vaplic_value(0x%x)\n",
        //         __func__, vaplic_targets[i].aplic_addr, vaplic_targets[i].value );
        //     f = false;
        // }

        vaplic_targets[i].value &= ~0x3F000;
        vaplic_targets[i].value |= (vsfile_hgei << APLIC_TARGET_GUEST_IDX_SHIFT);

        APLIC_REG_SET(priv->regs, vaplic_targets[i].aplic_addr, vaplic_targets[i].value);
    }
}

struct vaplic* vaplic_alloc(void)
{
    struct vaplic *v;

    v = xzalloc(struct vaplic);
    if ( !v )
        return NULL;

    printk("@@@ Aplic ALLOC=%p-%p\n", v, &v->regs.domaincfg);
    printk("-exec watch *(int*)0x%p\n", v);
        
    v->base.emulate_load = vaplic_emulate_load;
    v->base.emulate_store = vaplic_emulate_store;
    v->base.is_access = vaplic_is_access;

    /*
     * TODO: add a check in case of IMSIC isn't used?
     *       Will we support a system without IMSIC?
     */
    v->base.iomem_permit_access = imsic_permit_access;

    return v;
}

void vaplic_free(struct vaplic *v)
{
    xfree(v);
}
