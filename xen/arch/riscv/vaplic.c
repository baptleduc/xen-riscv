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
#include <asm/mmio.h>
#include <asm/vaplic.h>

#include "aplic-priv.h"

unsigned int __ro_after_init guest_aplic_num_sources;

#define VAPLIC_COMPATIBLE "riscv,aplic"

#define FDT_VAPLIC_INT_CELLS 2

#define AUTH_IRQ_BIT(d, irqn) \
    (((irqn) < (d)->arch.vintc->nr_virqs) && \
     test_bit(irqn, (d)->arch.vintc->used_irqs))

/*
 * Convert a byte offset (within a SETIP/CLRIP/SETIE/CLRIE register group) to
 * a 32-bit word index into the used_irqs bitmap. Each word covers 32
 * interrupt sources. For SOURCECFG and TARGET groups the same division also
 * yields the interrupt number directly, because those arrays store one 32-bit
 * register per source.
 */
#define regoffset_to_word_idx(reg_val) ((reg_val) / sizeof(uint32_t))

static uint32_t vaplic_target_read(const struct domain *d, unsigned int irqn)
{
    const struct vaplic *vaplic = to_vaplic(d);

    /* target[0] doesn't exist so irqn == 0 should be impossible */
    if ( !irqn || irqn >= vaplic->vintc.nr_virqs )
        return 0;

    return read_atomic(&vaplic->regs.target[irqn]);
}

static inline uint32_t generate_auth_mask(const struct domain *currd,
                                          unsigned int word_idx)
{
    unsigned int first_bit = word_idx * sizeof(uint32_t) * BITS_PER_BYTE;

    if ( word_idx >= DIV_ROUND_UP(currd->arch.vintc->nr_virqs,
                                  sizeof(uint32_t) * BITS_PER_BYTE) )
    {
        gdprintk(XENLOG_DEBUG, "incorrect word_idx(%u) is passed\n", word_idx);

        return 0;
    }

    return currd->arch.vintc->used_irqs[first_bit / BITS_PER_LONG] >>
           (first_bit % BITS_PER_LONG);
}

static bool vaplic_emulate_load(const struct vcpu *curr, paddr_t addr,
                                uint32_t *out)
{
    const struct domain *currd = curr->domain;
    const struct vaplic *vaplic = to_vaplic(currd);
    const unsigned int offset = addr & APLIC_CTRL_REGION_OFFSET_MASK;
    uint32_t auth_mask;
    unsigned int i;

    ASSERT(curr == current);

    switch ( offset )
    {
    case APLIC_DOMAINCFG:
        *out = vaplic->regs.domaincfg;

        return true;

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

        return true;

    case APLIC_SETIP_BASE ... APLIC_SETIP_LAST:
    case APLIC_CLRIP_BASE ... APLIC_CLRIP_LAST:
    case APLIC_SETIE_BASE ... APLIC_SETIE_LAST:
        i = regoffset_to_word_idx(offset & APLIC_SETCLR_OFFSET_MASK);
        auth_mask = generate_auth_mask(currd, i);

        break;

    case APLIC_TARGET_BASE ... APLIC_TARGET_LAST:
        /*
         * As target registers start from 1:
         *  0x3000 genmsi
         *  0x3004 target[1]
         *  0x3008 target[2]
         *   ...
         *  0x3FFC target[1023]
         * It is necessary to calculate an interrupt number by subtracting
         * APLIC_GENMSI instead of APLIC_TARGET_BASE.
         */
        i = regoffset_to_word_idx(offset - APLIC_GENMSI);

        *out = AUTH_IRQ_BIT(currd, i) ? vaplic_target_read(currd, i) : 0;

        return true;

    default:
        gdprintk(XENLOG_WARNING, "Unhandled APLIC read at offset %#x\n",
                 offset);

        return false;
    }

    *out = aplic_hw_read_reg(offset) & auth_mask;

    return true;
}

static bool vaplic_emulate_store(const struct vcpu *curr, paddr_t addr,
                                 uint32_t value)
{
    const struct domain *currd = curr->domain;
    unsigned int offset = addr & APLIC_CTRL_REGION_OFFSET_MASK;

    ASSERT(curr == current);

    switch ( offset )
    {
    case APLIC_SETIP_BASE ... APLIC_SETIP_LAST:
    case APLIC_CLRIP_BASE ... APLIC_CLRIP_LAST:
    case APLIC_SETIE_BASE ... APLIC_SETIE_LAST:
    case APLIC_CLRIE_BASE ... APLIC_CLRIE_LAST:
    {
        unsigned int word_idx =
            regoffset_to_word_idx(offset & APLIC_SETCLR_OFFSET_MASK);

        value &= generate_auth_mask(currd, word_idx);

        break;
    }

    case APLIC_SOURCECFG_BASE ... APLIC_SOURCECFG_LAST:
        if ( value & APLIC_SOURCECFG_D )
        {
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
         * APLIC_DOMAINCFG instead of APLIC_SOURCECFG_BASE.
         */
        if ( !AUTH_IRQ_BIT(currd,
                           regoffset_to_word_idx(offset - APLIC_DOMAINCFG)) )
            /* Interrupt not enabled, ignore it */
            return true;

        if ( value > APLIC_SOURCECFG_SM_LEVEL_LOW )
        {
            gdprintk(XENLOG_ERR,
                     "value(%#x) is incorrect for sourcecfg register\n",
                     value);

            return true;
        }

        break;

    case APLIC_TARGET_BASE ... APLIC_TARGET_LAST:
    {
        struct vaplic *vaplic = to_vaplic(currd);
        struct vcpu *target_vcpu;
        unsigned int guest_hart_idx = MASK_EXTR(value, APLIC_TARGET_HART_IDX);
        /*
         * Look at vaplic_emulate_load() for explanation why APLIC_GENMSI is
         * subtracted.
         */
        unsigned int srcn = regoffset_to_word_idx(offset - APLIC_GENMSI);

        if ( !AUTH_IRQ_BIT(currd, srcn) )
            /* Interrupt not enabled, ignore it */
            return true;

        target_vcpu = domain_vcpu(currd, guest_hart_idx);

        if ( !target_vcpu )
        {
            dprintk(XENLOG_ERR, "Invalid vCPU id in target register\n");

            /* Ignore such writings */
            return true;
        }

        if ( vaplic->regs.domaincfg & APLIC_DOMAINCFG_DM )
        {
            /*
             * A non-zero guest index asks for delivery to an interrupt file of
             * nested guest. The vIMSIC node has no riscv,guest-index-bits
             * property, so a guest is told its harts have no guest interrupt
             * files and the field is read-only zero for them. The write isn't
             * rejected (that would throw away a valid hart index and EIID);
             * instead the field is dropped, which is also what
             * aplic_msi_target_gen() does with it when programming the h/w.
             */
            if ( MASK_EXTR(value, APLIC_TARGET_GUEST_IDX) )
            {
                printk_once(XENLOG_WARNING
                            "%pd: vAPLIC target guest index != 0 is unsupported\n",
                            currd);

                /* Ignore such writes ... */
                return true;
            }

            write_atomic(&vaplic->regs.target[srcn], value);

            value = aplic_msi_target_gen(target_vcpu, value);
        }
        else
        {
            /*
             * IPRIO is WARL and zero isn't a legal value for it, so normalize
             * it once: the guest then reads back exactly what it gets.
             */
            unsigned int iprio = MASK_EXTR(value, APLIC_TARGET_IPRIO) ?:
                                 APLIC_TARGET_IPRIO_DEFAULT;
            unsigned long h = cpuid_to_hartid(guest_hart_idx);

            value = MASK_INSR(guest_hart_idx, APLIC_TARGET_HART_IDX) |
                    MASK_INSR(iprio, APLIC_TARGET_IPRIO);

            write_atomic(&vaplic->regs.target[srcn], value);

            value = MASK_INSR(h, APLIC_TARGET_HART_IDX) |
                    MASK_INSR(iprio, APLIC_TARGET_IPRIO);
        }

        break;
    }

    case APLIC_SETIPNUM:
    case APLIC_SETIPNUM_LE:
    case APLIC_CLRIPNUM:
    case APLIC_SETIENUM:
    case APLIC_CLRIENUM:
        if ( !value || !AUTH_IRQ_BIT(currd, value) )
            return true;

        break;

    case APLIC_DOMAINCFG:
    {
        struct vaplic *vaplic = to_vaplic(currd);

        vaplic->regs.domaincfg = APLIC_DOMAINCFG_RO |
                                 (value & APLIC_DOMAINCFG_WMASK);

        return true;
    }

    default:
    fail:
        gdprintk(XENLOG_WARNING,
                 "Unhandled APLIC write at offset %#x (value %#x)\n", offset,
                 value);

        return false;
    }

    aplic_hw_write_reg(offset, value);

    return true;
}

static int __init cf_check vaplic_make_domu_dt_node(struct kernel_info *kinfo)
{
    struct domain *d = kinfo->bd.d;
    int res;
    void *fdt = kinfo->fdt;
    unsigned int msi_parent_phandle;
    char vaplic_name[32];
    unsigned int aplic_size = APLIC_SIZE(d->max_vcpus);
    const __be32 reg[] = {
        cpu_to_be32(GUEST_APLIC_S_BASE >> 32),
        cpu_to_be32(GUEST_APLIC_S_BASE),
        cpu_to_be32(0),
        cpu_to_be32(aplic_size),
    };

    BUILD_BUG_ON(APLIC_SIZE(MAX_VIRT_CPUS) > UINT_MAX);

    res = snprintf(vaplic_name, ARRAY_SIZE(vaplic_name), "/soc/aplic@%lx",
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

    res = fdt_property_cell(fdt, "riscv,num-sources", guest_aplic_num_sources);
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

static const struct vintc_init_ops __initconstrel init_ops = {
    .make_domu_dt_node = vaplic_make_domu_dt_node,
};

static enum io_state cf_check vaplic_mmio_read(struct vcpu *v,
                                               mmio_info_t *info)
{
    uint32_t val;

    ASSERT(v == current);

    if ( info->len != sizeof(uint32_t) ||
         !IS_ALIGNED(info->gpa, sizeof(uint32_t)) )
    {
        gdprintk(XENLOG_DEBUG,
                 "VAPLIC: unaligned/wrong-width read gpa=%"PRIpaddr" len=%u\n",
                 info->gpa, info->len);
        return IO_ABORT;
    }

    if ( !vaplic_emulate_load(v, info->gpa, &val) )
        return IO_ABORT;

    /* APLIC registers are 32-bit; zero-extend to the guest register width. */
    info->data = val;

    return IO_HANDLED;
}

static enum io_state cf_check vaplic_mmio_write(struct vcpu *v,
                                                const mmio_info_t *info)
{
    ASSERT(v == current);

    if ( info->len != sizeof(uint32_t) ||
         !IS_ALIGNED(info->gpa, sizeof(uint32_t)) )
    {
        gdprintk(XENLOG_DEBUG,
                 "VAPLIC: unaligned/wrong-width write gpa=%"PRIpaddr" len=%u\n",
                 info->gpa, info->len);
        return IO_ABORT;
    }

    if ( !vaplic_emulate_store(v, info->gpa, info->data) )
        return IO_ABORT;

    return IO_HANDLED;
}

static const struct mmio_handler_ops vaplic_mmio_ops = {
    .read  = vaplic_mmio_read,
    .write = vaplic_mmio_write,
};

static const struct vintc_ops vintc_ops = {
    .vcpu_init = vcpu_imsic_init,
    .vcpu_deinit = vcpu_imsic_deinit,
    /*
     * MSI delivery is the only supported mode: aplic_init() panics on an
     * APLIC without an "msi-parent", so the vAPLIC state to save and restore
     * is always the IMSIC one.
     */
    .ctxt_switch_from = imsic_ctxt_switch_from,
    .ctxt_switch_to = imsic_ctxt_switch_to,
    .move_irqs = imsic_migrate_vcpu,
};

int domain_vaplic_init(struct domain *d)
{
    struct vaplic *vaplic = xvzalloc(struct vaplic);
    int rc;

    if ( !vaplic )
        return -ENOMEM;

    d->arch.vintc = &vaplic->vintc;
    d->arch.vintc->ops = &vintc_ops;
    d->arch.vintc->init_ops = &init_ops;

    vaplic->regs.domaincfg = APLIC_DOMAINCFG_RO;

    /*
     * APLIC source 0 is reserved; sources are numbered 1..guest_aplic_num_sources
     * and used directly as indices into used_irqs. Size the bitmap to
     * guest_aplic_num_sources + 1 so the highest source has a valid slot
     * (index 0 stays unused). Without the +1, vintc_reserve_virq() can't record
     * the top source, so domain_vintc_deinit() never releases it.
     */
    d->arch.vintc->nr_virqs = guest_aplic_num_sources + 1;

    /* Slot 0 is unused: APLIC source numbering starts at 1 (see used_irqs). */
    vaplic->regs.target = xvzalloc_array(uint32_t, d->arch.vintc->nr_virqs);
    if ( !vaplic->regs.target )
    {
        d->arch.vintc = NULL;
        xvfree(vaplic);

        return -ENOMEM;
    }

    vaplic->regs_start = GUEST_APLIC_S_BASE;
    vaplic->regs_size = APLIC_SIZE(d->max_vcpus);

    rc = register_mmio_handler(d, &vaplic_mmio_ops,
                               vaplic->regs_start, vaplic->regs_size);
    if ( rc )
    {
        d->arch.vintc = NULL;
        xvfree(vaplic->regs.target);
        xvfree(vaplic);
    }

    return rc;
}

void domain_vaplic_deinit(struct domain *d)
{
    struct vaplic *vaplic;

    if ( !d->arch.vintc )
        return;

    vaplic = to_vaplic(d);
    d->arch.vintc = NULL;
    xvfree(vaplic->regs.target);
    xvfree(vaplic);
}
