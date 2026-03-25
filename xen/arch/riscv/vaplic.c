/* SPDX-License-Identifier: MIT */
/*
 * xen/arch/riscv/vaplic.c
 *
 * Virtual RISC-V Advanced Platform-Level Interrupt Controller support
 *
 * Copyright (c) Microchip.
 * Copyright (c) Vates
 */

#include <xen/bitops.h>
#include <xen/errno.h>
#include <xen/iocap.h>
#include <xen/lib.h>
#include <xen/sched.h>
#include <xen/xvmalloc.h>

#include <asm/aia.h>
#include <asm/imsic.h>
#include <asm/intc.h>
#include <asm/vaplic.h>

#include "aplic-priv.h"

#define APLIC_REG_GET(addr, offset) \
    readl((void *)((vaddr_t)(addr) + offset))
#define APLIC_REG_SET(addr, offset, value) \
    writel(value, (void *)((vaddr_t)(addr) + offset))

#define AUTH_IRQ_BIT(irqnum) (auth_irq_bmp[(irqnum) / APLIC_NUM_REGS] & \
                              BIT((irqnum) % APLIC_NUM_REGS, U))

#define regval_to_irqn(reg_val) ((reg_val) / sizeof(uint32_t))

struct vaplic_priv {
    /* Contains a legal interrupts for a domain */
    uint32_t auth_irq_bmp[APLIC_NUM_REGS];
};

static bool is_irq_shared_among_domains(const struct domain *d,
                                        const unsigned int irq_num)
{
    struct domain *tmp;
    unsigned int reg_num = irq_num / APLIC_NUM_REGS;
    unsigned int bit_pos = irq_num % APLIC_NUM_REGS;

    for_each_domain ( tmp )
    {
        uint32_t *auth_irq_bmp;

        if ( tmp == d )
            continue;

        auth_irq_bmp = tmp->arch.vintc->private;

        if ( auth_irq_bmp[reg_num] & BIT(bit_pos, U) )
        {
            printk("%s: irq%d is shared between %pd and %pd\n", __func__,
                   irq_num, tmp, d);

            return true;
        }
    }

    return false;
}

int vaplic_map_device_irqs_to_domain(struct domain *d,
                                     struct dt_device_node *dev,
                                     bool need_mapping,
                                     struct rangeset *irq_ranges)
{
    unsigned int i, nirq;
    int res, irq;
    struct dt_raw_irq rirq;
    uint32_t *auth_irq_bmp = d->arch.vintc->private;
    unsigned int reg_num;

    nirq = dt_number_of_irq(dev);

    /* Give permission and map IRQs */
    for ( i = 0; i < nirq; i++ )
    {
        res = dt_device_get_raw_irq(dev, i, &rirq);
        if ( res )
        {
            printk(XENLOG_ERR "Unable to retrieve irq %u for %s\n",
                   i, dt_node_full_name(dev));
            return res;
        }

        /*
         * Don't map IRQ that have no physical meaning
         * ie: IRQ whose controller is not APLIC/IMSIC/PLIC.
         */
        if ( rirq.controller != dt_interrupt_controller )
        {
            dt_dprintk("irq %u not connected to primary controller."
                       "Connected to %s\n", i,
                       dt_node_full_name(rirq.controller));
            continue;
        }

        irq = platform_get_irq(dev, i);
        if ( irq < 0 )
        {
            printk("Unable to get irq %u for %s\n", i, dt_node_full_name(dev));
            return irq;
        }

        res = irq_permit_access(d, irq);
        if ( res )
        {
            printk(XENLOG_ERR "Unable to permit to %pd access to IRQ %u\n", d,
                   irq);
            return res;
        }

        reg_num = irq / APLIC_NUM_REGS;

        if ( is_irq_shared_among_domains(d, irq) )
        {
            printk("%s: Shared IRQ isn't supported\n", __func__);
            return -EINVAL;
        }

        auth_irq_bmp[reg_num] |= BIT(irq % APLIC_NUM_REGS, U);

        dt_dprintk("  - IRQ: %u\n", irq);

        if ( irq_ranges )
        {
            res = rangeset_add_singleton(irq_ranges, irq);
            if ( res )
                return res;
        }
    }

    return 0;
}

static int vaplic_emulate_load(const struct vcpu *vcpu,
                               const unsigned long addr, uint32_t *out)
{
    const struct vaplic *vaplic = to_vaplic(vcpu->domain->arch.vintc);
    struct aplic_priv *priv = vaplic->base.info->private;
    const unsigned long offset = addr & APLIC_REG_OFFSET_MASK;
    const uint32_t *auth_irq_bmp = vcpu->domain->arch.vintc->private;
    bool auth_bit;
    unsigned long flags;

    spin_lock_irqsave(&priv->lock, flags);

    switch ( offset )
    {
    case APLIC_DOMAINCFG:
        *out = vaplic->regs.domaincfg;
        break;

    case APLIC_SETIPNUM:
    case APLIC_SETIPNUM_LE:
    case APLIC_CLRIPNUM:
    case APLIC_SETIENUM:
        /*
         * Based on the RISC-V AIA sepc a read of these registers
         * always returns zero
         */
        *out = 0;
        break;

    case APLIC_SETIP_BASE ... APLIC_SETIP_LAST:
        auth_bit = auth_irq_bmp[regval_to_irqn(offset - APLIC_SETIP_BASE)];
        *out = APLIC_REG_GET(priv->regs, addr - priv->paddr_start) & auth_bit;
        break;

    case APLIC_CLRIP_BASE ... APLIC_CLRIP_LAST:
        auth_bit = auth_irq_bmp[regval_to_irqn(offset - APLIC_CLRIP_BASE)];
        *out = APLIC_REG_GET(priv->regs, addr - priv->paddr_start) & auth_bit;
        break;

    case APLIC_SETIE_BASE ... APLIC_SETIE_LAST:
        auth_bit = auth_irq_bmp[regval_to_irqn(offset - APLIC_CLRIP_BASE)];
        *out = APLIC_REG_GET(priv->regs, addr - priv->paddr_start) & auth_bit;
        break;

    case APLIC_CLRIE_BASE ... APLIC_CLRIE_LAST:
        auth_bit = auth_irq_bmp[regval_to_irqn(offset - APLIC_CLRIE_BASE)];
        *out = APLIC_REG_GET(priv->regs, addr - priv->paddr_start) & auth_bit;
        break;

    case APLIC_TARGET_BASE ... APLIC_TARGET_LAST:
        /*
         * As target registers start for 1:
         *  0x3000 genmsi
         *  0x3004 target[1]
         *  0x3008 target[2]
         *   ...
         *  0x3FFC target[1023]
         * It is necessary to calculate an interrupt number by substracting
         * of APLIC_GENMSI instead of APLIC_TARGET_BASE.
         */
        auth_bit = auth_irq_bmp[regval_to_irqn(offset - APLIC_GENMSI)];
        *out = APLIC_REG_GET(priv->regs, addr - priv->paddr_start) & auth_bit;
        break;

    default:
        spin_unlock_irqrestore(&priv->lock, flags);

        panic("%s: unsupported register offset: %#lx", __func__, offset);
    }

    spin_unlock_irqrestore(&priv->lock, flags);

    return 0;
}

static void vaplic_dm_update_target(const unsigned long hart_id, uint32_t *iprio)
{
    *iprio &= APLIC_TARGET_IPRIO_MASK;
    *iprio |= (hart_id << APLIC_TARGET_HART_IDX_SHIFT);
}

static void vaplic_update_target(const struct imsic_config *imsic,
                                 const int guest_id,
                                 const unsigned long hart_id, uint32_t *value)
{
    unsigned long group_index;
    unsigned int hhxw = imsic->group_index_bits;
    unsigned int lhxw = imsic->hart_index_bits;
    unsigned int hhxs = imsic->group_index_shift - IMSIC_MMIO_PAGE_SHIFT * 2;
    unsigned long base_ppn = imsic->msi[hart_id].base_addr >> IMSIC_MMIO_PAGE_SHIFT;

    group_index = (base_ppn >> (hhxs + 12)) & (BIT(hhxw, UL) - 1);

    *value &= APLIC_TARGET_EIID_MASK;
    *value |= guest_id << APLIC_TARGET_GUEST_IDX_SHIFT;
    *value |= hart_id << APLIC_TARGET_HART_IDX_SHIFT;
    *value |= group_index << (lhxw + APLIC_TARGET_HART_IDX_SHIFT) ;
}

#define CALC_REG_VALUE(base) \
{ \
    uint32_t index; \
    uint32_t tmp_val; \
    index = regval_to_irqn(offset - base); \
    tmp_val = APLIC_REG_GET(priv->regs, aplic_addr) & ~auth_irq_bmp[index]; \
    value &= auth_irq_bmp[index]; \
    value |= tmp_val; \
}

static int cf_check vaplic_emulate_store(const struct vcpu *vcpu,
                                         unsigned long addr, uint32_t value)
{
    struct vaplic *vaplic = to_vaplic(vcpu->domain->arch.vintc);
    struct aplic_priv *priv = vaplic->base.info->private;
    uint32_t offset = addr & APLIC_REG_OFFSET_MASK;
    unsigned long aplic_addr = addr - priv->paddr_start;
    const uint32_t *auth_irq_bmp = vcpu->domain->arch.vintc->private;
    unsigned long flags;

    spin_lock_irqsave(&priv->lock, flags);

    switch ( offset )
    {
    case APLIC_SETIP_BASE ... APLIC_SETIP_LAST:
        CALC_REG_VALUE(APLIC_SETIP_BASE);
        break;

    case APLIC_CLRIP_BASE ... APLIC_CLRIP_LAST:
        CALC_REG_VALUE(APLIC_CLRIP_BASE);
        break;

    case APLIC_SETIE_BASE ... APLIC_SETIE_LAST:
        CALC_REG_VALUE(APLIC_SETIE_BASE);
        break;

    case APLIC_CLRIE_BASE ... APLIC_CLRIE_LAST:
        CALC_REG_VALUE(APLIC_CLRIE_BASE);
        break;

    case APLIC_SOURCECFG_BASE ... APLIC_SOURCECFG_LAST:
        /* We don't support delagation, so bit10 if sourcecfg should be 0 */
        ASSERT(!(value & BIT(10, U)));

        /*
         * As sourcecfg register starts from 1:
         *   0x0000 domaincfg
         *   0x0004 sourcecfg[1]
         *   0x0008 sourcecfg[2]
         *    ...
         *   0x0FFC sourcecfg[1023]
         * It is necessary to calculate an interrupt number by substracting
         * of APLIC_DOMAINCFG instead of APLIC_SOURCECFG_BASE.
         */
        if ( !AUTH_IRQ_BIT(regval_to_irqn(offset - APLIC_DOMAINCFG)) )
            /* interrupt not enabled, ignore it */
            goto exit;

        break;

    case APLIC_TARGET_BASE ... APLIC_TARGET_LAST:
        struct vcpu *target_vcpu = NULL;

        /*
         * Look at vaplic_emulate_load() for explanation why
         * APLIC_GENMSI is subtracted.
         */
        if ( !AUTH_IRQ_BIT(regval_to_irqn(offset - APLIC_GENMSI)) )
            /* interrupt not enabled, ignore it */
            goto exit;

        for ( int i = 0; i < vcpu->domain->max_vcpus; i++ )
        {
            struct vcpu *v = vcpu->domain->vcpu[i];

            if ( v->vcpu_id == (value >> APLIC_TARGET_HART_IDX_SHIFT) )
            {
                target_vcpu = v;
                break;
            }
        }

        ASSERT(target_vcpu);

        if ( !(vaplic->regs.domaincfg & APLIC_DOMAINCFG_DM) )
        {
            vaplic_dm_update_target(cpuid_to_hartid(target_vcpu->processor),
                                    &value);
        }
        else
            vaplic_update_target(priv->imsic_cfg,
                                 vcpu_guest_file_id(target_vcpu),
                                 cpuid_to_hartid(target_vcpu->processor),
                                 &value);

        break;

    case APLIC_SETIPNUM:
    case APLIC_SETIPNUM_LE:
    case APLIC_CLRIPNUM:
    case APLIC_SETIENUM:
    case APLIC_CLRIENUM:
        if ( AUTH_IRQ_BIT(value) )
            break;

        goto exit;

    case APLIC_DOMAINCFG:
        /*
         * TODO:
         * The domaincfg register has this format:
         * bits 31:24 read-only 0x80
         * bit 8      IE
         * bit 7      read-only 0
         * bit 2      DM (WARL)
         * bit 0      BE (WARL)
         *
         * The most interesting bit for us is IE(Interrupt Enable) bit.
         * At the moment, at least, Linux doesn't use domaincfg.IE bit to
         * disable interrupts globally, but if one day someone will use it
         * then extra actions should be done.
         */

        printk_once("%s: Nothing to do, domaincfg is set by aplic during "
                    "initialization in Xen\n", __func__);

        goto exit;

    default:
        spin_unlock_irqrestore(&priv->lock, flags);

        panic("%s: unsupported register offset: %#x\n", __func__, offset);
    }

    APLIC_REG_SET(priv->regs, aplic_addr, value);

 exit:
    spin_unlock_irqrestore(&priv->lock, flags);

    return 0;
}

static int cf_check vaplic_is_access(const struct vcpu *vcpu,
                                     const unsigned long addr)
{
    const struct vaplic *vaplic = to_vaplic(vcpu->domain->arch.vintc);
    const struct aplic_priv *priv = vaplic->base.info->private;
    const paddr_t paddr_end = priv->paddr_start + priv->size;

    /* check if it is an APLIC access */
    if ( priv->paddr_start <= addr && addr < paddr_end )
        return 1;

    return 0;
}

static int __init cf_check vcpu_vaplic_init(struct vcpu *v)
{
    int rc = 0;

    rc = vcpu_imsic_init(v);
    if ( rc )
        return rc;

    imsic_set_guest_file_id(v, vgein_assign(v));

    return rc;
}

void vaplic_reconfigure_target(struct vcpu *v, unsigned int guest_file_id, unsigned long old_pcpu)
{
    struct vintc *vintc = v->domain->arch.vintc;
    uint32_t *auth_irq_bmp = vintc->private;
    struct aplic_priv *priv = to_vaplic(vintc)->base.info->private;
    unsigned long flags;

    /* Support only MSI mode at the moment */
    BUG_ON(!has_msi_support());

    spin_lock_irqsave(&priv->lock, flags);

    for ( unsigned int reg = 0; reg < APLIC_NUM_REGS; reg++ )
    {
        if ( !hweight32(auth_irq_bmp[reg]) )
            continue;

        dprintk(XENLOG_INFO, "hweight(%d)\n", hweight32(auth_irq_bmp[reg]));

        for_each_set_bit ( irqn, auth_irq_bmp[reg] )
        {
            unsigned int full_irqn = reg * APLIC_NUM_REGS + irqn;
            unsigned long target_offset =
                APLIC_TARGET_BASE + (full_irqn - 1) * sizeof(uint32_t);
            uint32_t target_val;
            unsigned int guest_index, hart_index;

            target_val =  APLIC_REG_GET(priv->regs, target_offset);

            guest_index = MASK_EXTR(target_val, APLIC_TARGET_GUEST_IDX_MASK);
            hart_index = MASK_EXTR(target_val, APLIC_TARGET_HART_IDX_MASK);

            dprintk(XENLOG_INFO, ">>> irqn(%d) guest_file_id(%d) == target.guest_index(%d) "
                    " old_pcpu(%ld) == target.hart_index(%d)\n", full_irqn,
                    guest_file_id, guest_index, old_pcpu, hart_index);

            if ( (guest_index != guest_file_id) || (hart_index != old_pcpu) )
                continue;

            vaplic_update_target(priv->imsic_cfg,
                                 vcpu_guest_file_id(v),
                                 cpuid_to_hartid(v->processor),
                                 &target_val);
            
            dprintk(XENLOG_INFO, "%pv migrates to pCPU%d and uses guest_file_id%d\n", v,
                    MASK_EXTR(target_val, APLIC_TARGET_HART_IDX_MASK),
                    MASK_EXTR(target_val, APLIC_TARGET_GUEST_IDX_MASK));

            APLIC_REG_SET(priv->regs, target_offset, target_val);
        }
    }

    spin_unlock_irqrestore(&priv->lock, flags);
}

static void cf_check vaplic_move_irqs(struct vcpu *v)
{
    /* At the moment, we support only the case with MSI support */
    BUG_ON(!has_msi_support());

    imsic_migrate_vcpu(v);
}

static const struct vintc_ops vaplic_ops = {
    .vcpu_init = vcpu_vaplic_init,
    .map_device_irqs_to_domain = vaplic_map_device_irqs_to_domain,
    .is_access = vaplic_is_access,
    .emulate_store = vaplic_emulate_store,
    .emulate_load = vaplic_emulate_load,
    .move_irqs = vaplic_move_irqs,
};

static struct vintc * __init vaplic_alloc(void)
{
    struct vaplic *v = NULL;

    v = xvzalloc(struct vaplic);
    if ( !v )
        return NULL;

    return &v->base;
}

int __init domain_vaplic_init(struct domain *d)
{
    int ret = 0;

    d->arch.vintc = vaplic_alloc();
    if ( !d->arch.vintc )
    {
        ret = -ENOMEM;
        goto fail;
    }

    d->arch.vintc->ops = &vaplic_ops;
    to_vaplic(d->arch.vintc)->regs.domaincfg =
        APLIC_DOMAINCFG_IE | APLIC_DOMAINCFG_DM;

    d->arch.vintc->private = xvzalloc(struct vaplic_priv);
    if ( !d->arch.vintc->private )
    {
        ret = -ENOMEM;
        goto fail;
    }

    return ret;

 fail:
    domain_vaplic_deinit(d);

    return ret;
}

void __init domain_vaplic_deinit(struct domain *d)
{
    struct vintc *vintc = d->arch.vintc;
    struct vaplic *vaplic = to_vaplic(vintc);

    XVFREE(vintc->private);
    XVFREE(vaplic);
}

void vaplic_state_save(struct vcpu *v)
{
    if ( has_msi_support() )
        imsic_state_save(v);
    else
        BUG_ON("unimplemented");
}

void vaplic_state_restore(struct vcpu *v)
{
    if ( has_msi_support() )
        imsic_state_restore(v);
    else
        BUG_ON("unimplemented");
}
