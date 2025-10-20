/* SPDX-License-Identifier: MIT */
/*
 * xen/arch/riscv/vaplic.c
 *
 * Virtual RISC-V Advanced Platform-Level Interrupt Controller support
 *
 * Copyright (c) Microchip.
 * Copyright (c) Vates
 */

#include <xen/errno.h>
#include <xen/fdt-kernel.h>
#include <xen/libfdt/libfdt.h>
#include <xen/sched.h>
#include <xen/xvmalloc.h>

#include <asm/aia.h>
#include <asm/imsic.h>
#include <asm/intc.h>
#include <asm/vaplic.h>

#include "aplic-priv.h"

#define VAPLIC_COMPATIBLE "riscv,aplic"
#define VAPLIC_NUM_SOURCES 96

#define FDT_VAPLIC_INT_CELLS 2

#define AUTH_IRQ_BIT(d, irqn) ( \
    ((irqn) <= (d)->arch.vintc->irq_nums) && \
    test_bit(irqn, (d)->arch.vintc->allocated_irqs) )

#define regindx_to_irqn(reg_val) ((reg_val) / sizeof(uint32_t))

static inline uint32_t generate_auth_mask(const struct domain *d,
                                          unsigned int irqsn)
{
    if ( irqsn >= DIV_ROUND_UP(d->arch.vintc->irq_nums,
                               sizeof(uint32_t) * BITS_PER_BYTE) )
    {
        dprintk(XENLOG_DEBUG, "incorrect irqsn(%d) is passed\n", irqsn);

        return 0U;
    }

    return *((uint32_t *)d->arch.vintc->allocated_irqs + irqsn);
}

static int vaplic_emulate_load(const struct vcpu *vcpu,
                               const unsigned long addr, uint32_t *out)
{
    const struct domain *d = vcpu->domain;
    const struct vaplic *vaplic = to_vaplic(d);
    const unsigned int offset = addr & APLIC_REG_OFFSET_MASK;
    uint32_t auth_mask;
    unsigned int i;

    switch ( offset )
    {
    case APLIC_DOMAINCFG:
        *out = vaplic->regs.domaincfg;

        return 0;

    case APLIC_SETIPNUM:
    case APLIC_SETIPNUM_LE:
    case APLIC_CLRIPNUM:
    case APLIC_SETIENUM:
    case APLIC_CLRIENUM:
    case APLIC_CLRIE_BASE ... APLIC_CLRIE_LAST:
        /*
         * Based on the RISC-V AIA spec a read of these registers
         * always returns zero
         */
        *out = 0;

        return 0;

    case APLIC_SETIP_BASE ... APLIC_SETIP_LAST:
    case APLIC_CLRIP_BASE ... APLIC_CLRIP_LAST:
    case APLIC_SETIE_BASE ... APLIC_SETIE_LAST:
        i = regindx_to_irqn(offset & APLIC_SETCLR_OFFSET_MASK);
        auth_mask = generate_auth_mask(d, i);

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
        i = regindx_to_irqn(offset - APLIC_GENMSI);

        if ( !AUTH_IRQ_BIT(d, i) )
        {
            *out = 0;

            return 0;
        }

        auth_mask = ~0U;

        break;

    default:
        gdprintk(XENLOG_WARNING, "Unhandled APLIC read at offset %#x\n",
                 offset);

        domain_crash(vcpu->domain);

        return -EINVAL;
    }

    *out = aplic_hw_read_reg(offset, auth_mask);

    return 0;
}

static uint32_t aplic_msi_target_gen(const struct vcpu *target_vcpu,
                                     uint32_t base_val)
{
    const struct imsic_config *imsic = imsic_get_config();
    unsigned int guest_id = vcpu_guest_file_id(target_vcpu);
    unsigned long hart_id = cpuid_to_hartid(target_vcpu->processor);
    unsigned long group_index;
    unsigned int hhxw = imsic->group_index_bits;
    unsigned int lhxw = imsic->hart_index_bits;
    unsigned int hhxs = imsic->group_index_shift - IMSIC_MMIO_PAGE_SHIFT * 2;
    unsigned long base_ppn = imsic->msi[hart_id].base_addr >> IMSIC_MMIO_PAGE_SHIFT;

    group_index = (base_ppn >> (hhxs + IMSIC_MMIO_PAGE_SHIFT)) & (BIT(hhxw, UL) - 1);

    base_val &= APLIC_TARGET_EIID_MASK;
    base_val |= guest_id << APLIC_TARGET_GUEST_IDX_SHIFT;
    base_val |= hart_id << APLIC_TARGET_HART_IDX_SHIFT;
    base_val |= group_index << (lhxw + APLIC_TARGET_HART_IDX_SHIFT);

    return base_val;
}

static int cf_check vaplic_emulate_store(const struct vcpu *vcpu,
                                         unsigned long addr, uint32_t value)
{
    int rc = -EINVAL;
    const struct domain *d = vcpu->domain;
    unsigned int offset = addr & APLIC_REG_OFFSET_MASK;

    switch ( offset )
    {
    case APLIC_SETIP_BASE ... APLIC_SETIP_LAST:
    case APLIC_CLRIP_BASE ... APLIC_CLRIP_LAST:
    case APLIC_SETIE_BASE ... APLIC_SETIE_LAST:
    case APLIC_CLRIE_BASE ... APLIC_CLRIE_LAST:
    {
        unsigned int irqn = regindx_to_irqn(offset & APLIC_SETCLR_OFFSET_MASK);
        value &= generate_auth_mask(d, irqn);

        break;
    }

    case APLIC_SOURCECFG_BASE ... APLIC_SOURCECFG_LAST:
        if ( value & APLIC_SOURCECFG_D )
        {
            rc = -EOPNOTSUPP;

            dprintk(XENLOG_ERR, "APLIC_SOURCECFG_D isn't supported\n");

            goto fail;
        }

        /*
         * As sourcecfg register starts from 1:
         *   0x0000 domaincfg
         *   0x0004 sourcecfg[1]
         *   0x0008 sourcecfg[2]
         *    ...
         *   0x0FFC sourcecfg[1023]
         * It is necessary to calculate an interrupt number by subtracting
         * of APLIC_DOMAINCFG instead of APLIC_SOURCECFG_BASE.
         */
        if ( !AUTH_IRQ_BIT(d, regindx_to_irqn(offset - APLIC_DOMAINCFG)) )
            /* Interrupt not enabled, ignore it */
            return 0;

        if ( value > APLIC_SOURCECFG_SM_LEVEL_LOW )
        {
            gdprintk(XENLOG_ERR,
                     "value(%u) is incorrect for sourcecfg register\n", value);

            return 0;
        }

        break;

    case APLIC_TARGET_BASE ... APLIC_TARGET_LAST:
    {
        struct vcpu *target_vcpu = NULL;

        /*
         * Look at vaplic_emulate_load() for explanation why
         * APLIC_GENMSI is subtracted.
         */
        if ( !AUTH_IRQ_BIT(d, regindx_to_irqn(offset - APLIC_GENMSI)) )
            /* Interrupt not enabled, ignore it */
            return 0;

        for ( unsigned int i = 0; i < vcpu->domain->max_vcpus; i++ )
        {
            struct vcpu *v = vcpu->domain->vcpu[i];

            if ( v->vcpu_id == (value >> APLIC_TARGET_HART_IDX_SHIFT) )
            {
                target_vcpu = v;
                break;
            }
        }

        if ( !target_vcpu )
        {
            dprintk(XENLOG_ERR, "Invalid vCPU id in target register\n");

            /* Ignore such writings */
            return 0;
        }

        value = aplic_msi_target_gen(target_vcpu, value);

        break;
    }

    case APLIC_SETIPNUM:
    case APLIC_SETIPNUM_LE:
    case APLIC_CLRIPNUM:
    case APLIC_SETIENUM:
    case APLIC_CLRIENUM:
        if ( !value || !AUTH_IRQ_BIT(d, value) )
            return 0;

        break;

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

        printk_once("%s: Ignore writes to domaincfg as it is set by aplic "
                    " during initialization in Xen\n", __func__);

        return 0;

    default:
        goto fail;
    }

    aplic_hw_write_reg(offset, value);

    return 0;

 fail:
    domain_crash(vcpu->domain,
                 "Unhandled APLIC write at offset %#x (value %#x)\n", offset,
                 value);

    return rc;
}

static bool cf_check vaplic_is_access(const struct vcpu *vcpu,
                                      unsigned long addr)
{
    const struct vaplic *vaplic = to_vaplic(vcpu->domain);
    paddr_t start = vaplic->regs_start;
    paddr_t end = vaplic->regs_start + vaplic->regs_size;

    if ( addr & 0x3 )
    {
        dprintk(XENLOG_DEBUG,
                "APLIC MMIO address should be properly aligned\n");

        return false;
    }

    /* check if it is an APLIC access */
    if ( start <= addr && addr < end )
        return true;

    return false;
}

static int cf_check vcpu_vaplic_init(struct vcpu *v)
{
    int rc = 0;
    unsigned int vgein_id;

    rc = vcpu_imsic_init(v);
    if ( rc )
        return rc;

    if ( !(vgein_id = vgein_assign(v)) )
    {
        printk("Software interrupt files aren't supported\n");
        rc = -EOPNOTSUPP;
        goto fail;
    }

    imsic_set_guest_file_id(v, vgein_id);

    return rc;

 fail:
    vcpu_imsic_deinit(v);

    return rc;
}

static int __init cf_check vaplic_make_domu_dt_node(struct kernel_info *kinfo)
{
    struct domain *d = kinfo->bd.d;
    int res = 0;
    void *fdt = kinfo->fdt;
    unsigned int msi_parent_phandle;
    char vaplic_name[128];
    paddr_t aplic_addr = GUEST_APLIC_S_BASE;
    paddr_t aplic_size = APLIC_SIZE(d->max_vcpus);
    const __be32 reg[] = {
        cpu_to_be32(aplic_addr >> 32),
        cpu_to_be32(aplic_addr),
        cpu_to_be32(aplic_size >> 32),
        cpu_to_be32(aplic_size),
    };
    struct vintc *vintc = d->arch.vintc;
    struct vaplic *vaplic = to_vaplic(d);

    vaplic->regs_start = GUEST_APLIC_S_BASE;
    vaplic->regs_size = aplic_size;

    res = snprintf(vaplic_name, sizeof(vaplic_name), "/soc/aplic@%x",
                   GUEST_APLIC_S_BASE);
    if ( res >= sizeof(vaplic_name) )
    {
        dprintk(XENLOG_DEBUG, "vaplic name is truncated\n");
        return -ENOBUFS;
    }

    res = vimsic_make_domu_dt_node(kinfo, &msi_parent_phandle);
    if ( res )
        return res;

    res = fdt_begin_node(fdt, vaplic_name);
    if ( res )
        return res;

    res = fdt_property_cell(fdt, "#interrupt-cells", FDT_VAPLIC_INT_CELLS);
    if ( res )
        return res;

    res = fdt_property(fdt, "reg", reg, sizeof(reg));
    if ( res )
        return res;

    res = fdt_property_cell(fdt, "riscv,num-sources", vintc->irq_nums);
    if ( res )
        return res;

    res = fdt_property(fdt, "interrupt-controller", NULL, 0);
    if ( res )
        return res;

    res = fdt_property_string(fdt, "compatible", VAPLIC_COMPATIBLE);
    if ( res )
        return res;

    res = fdt_property_cell(fdt, "msi-parent", msi_parent_phandle);
    if ( res )
        return res;

    res = fdt_property_cell(fdt, "phandle", kinfo->phandle_intc);
    if ( res )
        return res;

    return fdt_end_node(fdt);
}

static const struct vintc_init_ops __initdata init_ops = {
    .make_domu_dt_node = vaplic_make_domu_dt_node,
};

static const struct vintc_ops vintc_ops = {
    .vcpu_init = vcpu_vaplic_init,
    .is_access = vaplic_is_access,
    .emulate_store = vaplic_emulate_store,
    .emulate_load = vaplic_emulate_load,
};

int __init domain_vaplic_init(struct domain *d)
{
    struct vaplic *vaplic = xvzalloc(struct vaplic);

    if ( !vaplic )
        return -ENOMEM;

    d->arch.vintc = &vaplic->vintc;
    d->arch.vintc->ops = &vintc_ops;
    d->arch.vintc->init_ops = &init_ops;

    vaplic->regs.domaincfg = APLIC_DOMAINCFG_IE | APLIC_DOMAINCFG_DM |
                             APLIC_DOMAINCFG_RO80;

    d->arch.vintc->irq_nums = min(intc_irq_nums(),
                                  VAPLIC_NUM_SOURCES + 0U);

    return 0;
}

void __init domain_vaplic_deinit(struct domain *d)
{
    struct vaplic *vaplic = to_vaplic(d);

    xvfree(vaplic);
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
