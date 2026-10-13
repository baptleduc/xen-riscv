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

static bool vaplic_is_msi_mode(const struct vaplic *vaplic)
{
    return vaplic->regs.domaincfg & APLIC_DOMAINCFG_DM;
}

static uint32_t vaplic_target_read(const struct domain *d, unsigned int irqn)
{
    const struct vaplic *vaplic = to_vaplic(d);

    /* target[0] doesn't exist so irqn == 0 should be impossible */
    if ( !irqn || irqn >= vaplic->vintc.nr_virqs )
        return 0;

    return read_atomic(&vaplic->regs.sources[irqn].target);
}

/* Decode the target vCPU from a TARGET snapshot (NULL if none). */
static struct vcpu *vaplic_target_decode_vcpu(const struct domain *d,
                                              uint32_t target)
{
    unsigned int hart_idx = MASK_EXTR(target, APLIC_TARGET_HART_IDX);

    /*
     * Skip a source whose EIID is 0, e.g. one still holding its reset
     * value: interrupt identity 0 isn't valid at any IMSIC interrupt file,
     * so such a source delivers nothing and needs no retargeting.
     * The hart index range check is only a guard: the write path refuses to
     * record values with an out-of-range hart index.
     */
    if ( !(target & APLIC_TARGET_EIID) || hart_idx >= d->max_vcpus )
        return NULL;

    return d->vcpu[hart_idx];
}

void vaplic_reconfigure_target(const struct vcpu *v)
{
    struct domain *d = v->domain;
    struct vaplic *vaplic = to_vaplic(d);
    struct vimsic_state *vimsic_state = v->arch.vimsic_state;
    unsigned int irqn;

    bitmap_for_each ( irqn, d->arch.vintc->used_irqs, d->arch.vintc->nr_virqs )
    {
        struct vaplic_source *src = &vaplic->regs.sources[irqn];
        unsigned long flags;
        uint32_t target;

        /* APLIC interrupt sources start from 1, there is no source 0. */
        if ( !irqn )
            continue;

        spin_lock_irqsave(&src->lock, flags);

        target = read_atomic(&src->target);

        if ( vaplic_target_decode_vcpu(d, target) == v )
        {
            /*
             * IRQs are already off under src->lock so no need for *_irqsave
             * here.
             */
            read_lock(&vimsic_state->vsfile_lock);
            aplic_hw_write_reg(offsetof(struct aplic_regs, target[irqn - 1]),
                               aplic_msi_target_gen(v, target));
            read_unlock(&vimsic_state->vsfile_lock);
        }

        spin_unlock_irqrestore(&src->lock, flags);
    }
}

static uint32_t generate_auth_mask(const struct domain *currd,
                                   unsigned int word_idx)
{
    unsigned int first_bit = word_idx * sizeof(uint32_t) * BITS_PER_BYTE;

    if ( word_idx >= DIV_ROUND_UP(currd->arch.vintc->nr_virqs,
                                  sizeof(uint32_t) * BITS_PER_BYTE) )
    {
        gdprintk(XENLOG_DEBUG, "incorrect word_idx(%u)\n", word_idx);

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
    const unsigned int offset = addr - vaplic->regs_start;
    uint32_t auth_mask;
    unsigned int i;

    ASSERT(curr == current);

    /*
     * Starting at offset 0x4000, the control region may hold IDC structures,
     * which are used only in direct delivery mode. vAPLIC supports only MSI
     * delivery mode and doesn't implement them, so all the bytes from there
     * on are reserved: they read as zero and writes to them are ignored.
     */
    if ( offset >= APLIC_IDC_BASE )
    {
        gdprintk(XENLOG_DEBUG, "Unimplemented APLIC IDC read at offset %#x\n",
                 offset);
        *out = 0;

        return true;
    }

    switch ( offset )
    {
    case APLIC_DOMAINCFG:
        *out = vaplic->regs.domaincfg;

        return true;

    case APLIC_SETIP_BASE ... APLIC_SETIP_LAST:
    case APLIC_CLRIP_BASE ... APLIC_CLRIP_LAST:
    case APLIC_SETIE_BASE ... APLIC_SETIE_LAST:
        i = regoffset_to_word_idx(offset & APLIC_SETCLR_OFFSET_MASK);
        auth_mask = generate_auth_mask(currd, i);

        break;

    case APLIC_SETIPNUM:
    case APLIC_CLRIPNUM:
    case APLIC_SETIENUM:
    case APLIC_CLRIE_BASE ... APLIC_CLRIE_LAST:
    case APLIC_CLRIENUM:
    case APLIC_SETIPNUM_LE:
        /*
         * Based on the RISC-V AIA spec a read of these registers
         * always returns zero
         */
        *out = 0;

        return true;

    case APLIC_GENMSI:
        /*
         * genmsi is read-only zero in direct delivery mode. In MSI delivery
         * mode, vaplic_emulate_store() sends an extempore MSI before the
         * write to genmsi completes, so Busy always reads as zero.
         */
        *out = vaplic_is_msi_mode(vaplic) ? read_atomic(&vaplic->regs.genmsi)
                                          : 0;

        return true;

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
    struct vaplic *vaplic = to_vaplic(currd);
    unsigned int offset = addr - vaplic->regs_start;

    ASSERT(curr == current);

    /* The IDC area is reserved (see vaplic_emulate_load()), ignore writes. */
    if ( offset >= APLIC_IDC_BASE )
    {
        gdprintk(XENLOG_DEBUG,
                 "Unimplemented APLIC IDC write at offset %#x (value %#x)\n",
                 offset, value);

        return true;
    }

    switch ( offset )
    {
    case APLIC_DOMAINCFG:
        vaplic->regs.domaincfg = APLIC_DOMAINCFG_RO |
                                 (value & APLIC_DOMAINCFG_WMASK);

        return true;

    case APLIC_SOURCECFG_BASE ... APLIC_SOURCECFG_LAST:
        /*
         * Only D (bit 10) and SM (bits 2:0) are implemented, the rest of the
         * bits are reserved and read as zero, so ignore what a guest writes
         * to them.
         */
        value &= APLIC_SOURCECFG_WMASK;

        if ( value & APLIC_SOURCECFG_D )
        {
            gdprintk(XENLOG_ERR, "APLIC_SOURCECFG_D isn't supported\n");

            goto fail;
        }

        /*
         * SM is WARL, so the reserved values 0x2 and 0x3 need no handling
         * here: vAPLIC keeps no shadow copy of sourcecfg[], the value is
         * written straight to the h/w register and is read back from it, so
         * it is the h/w which substitutes a legal value for an illegal one.
         *
         * TODO: when vAPLIC starts to shadow sourcecfg[], the WARL behaviour
         * will have to be emulated here instead, e.g.:
         *   if ( value == 0x2 || value == 0x3 )
         *       value = APLIC_SOURCECFG_SM_INACTIVE;
         */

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

        break;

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

    case APLIC_SETIPNUM:
    case APLIC_CLRIPNUM:
    case APLIC_SETIENUM:
    case APLIC_CLRIENUM:
    case APLIC_SETIPNUM_LE:
        if ( !value || !AUTH_IRQ_BIT(currd, value) )
            return true;

        break;

    case APLIC_GENMSI:
    {
        struct vcpu *target_vcpu;

        /* genmsi is read-only zero in direct delivery mode. */
        if ( !vaplic_is_msi_mode(vaplic) )
            return true;

        /*
         * Hart Index and EIID behave as in a target register, Busy is
         * read-only and all the other bits are reserved.
         */
        value &= APLIC_GENMSI_HART_IDX | APLIC_GENMSI_EIID;

        target_vcpu = domain_vcpu(currd,
                                  MASK_EXTR(value, APLIC_GENMSI_HART_IDX));
        if ( !target_vcpu )
        {
            gdprintk(XENLOG_ERR, "Invalid vCPU id in genmsi\n");

            /* Ignore such writings */
            return true;
        }

        write_atomic(&vaplic->regs.genmsi, value);

        /*
         * The physical genmsi has no Guest Index field, so it can't send an
         * MSI to a guest interrupt file. Do what it would do instead: wait for
         * the MSIs sent to the target's interrupt file earlier to arrive, and
         * only then make EIID pending there.
         *
         * The wait has to be done by the pCPU owning the target's interrupt
         * file, possibly not this one, and reaching another pCPU through an
         * IPI takes IRQs enabled, while a trap taken from a guest is handled
         * with them disabled. Enable them for the time of the wait: no lock
         * is held here, and the CSRs describing the trap have been read
         * already.
         */
        ASSERT(!local_irq_is_enabled());
        local_irq_enable();
        vcpu_imsic_aplic_sync(target_vcpu);
        local_irq_disable();

        /*
         * A vCPU which has never run has no interrupt file to send the MSI
         * to, and the one it is given later starts zeroed anyway.
         */
        if ( vcpu_imsic_inject(target_vcpu,
                               MASK_EXTR(value, APLIC_GENMSI_EIID)) )
            gdprintk(XENLOG_DEBUG, "genmsi: %pv has no interrupt file\n",
                     target_vcpu);

        return true;
    }

    case APLIC_TARGET_BASE ... APLIC_TARGET_LAST:
    {
        /*
         * Look at vaplic_emulate_load() for explanation why APLIC_GENMSI is
         * subtracted.
         */
        unsigned int srcn = regoffset_to_word_idx(offset - APLIC_GENMSI);

        if ( !AUTH_IRQ_BIT(currd, srcn) )
            /* Interrupt not enabled, ignore it */
            return true;

        if ( vaplic_is_msi_mode(vaplic) )
        {
            struct vaplic_source *src = &vaplic->regs.sources[srcn];
            struct vcpu *target_vcpu;
            unsigned int guest_hart_idx =
                MASK_EXTR(value, APLIC_TARGET_HART_IDX);
            unsigned long flags;
            struct vimsic_state *vimsic_state;

            target_vcpu = domain_vcpu(currd, guest_hart_idx);

            if ( !target_vcpu )
            {
                gdprintk(XENLOG_ERR, "Invalid vCPU id in target register\n");

                /* Ignore such writings */
                return true;
            }

            vimsic_state = target_vcpu->arch.vimsic_state;

            /*
             * A non-zero guest index asks for delivery to an interrupt file
             * of a nested guest. The vIMSIC node has no riscv,guest-index-bits
             * property, so a guest is told its harts have no guest interrupt
             * files and the field reads as zero for them. Such a write is
             * illegal and is therefore ignored as a whole: the stored copy
             * keeps the zero it was allocated with, so the field never needs
             * to be masked out here.
             * What ends up in the h/w register is Xen's own value anyway:
             * aplic_msi_target_gen() overwrites the field with
             * vcpu_guest_file_id() of the target vCPU.
             */
            if ( MASK_EXTR(value, APLIC_TARGET_GUEST_IDX) )
            {
                printk_once(XENLOG_WARNING
                            "%pd: vAPLIC target guest index != 0 is unsupported\n",
                            currd);

                return true;
            }

            /*
             * src->lock keeps the stored copy and the h/w register updated
             * as a pair against vaplic_reconfigure_target().
             */
            spin_lock_irqsave(&src->lock, flags);

            write_atomic(&src->target, value);

            /* IRQs are already off under src->lock. */
            read_lock(&vimsic_state->vsfile_lock);

            /*
             * The h/w register names the hart and the guest interrupt file
             * MSIs are sent to, and there is none of either until the target
             * vCPU is given a h/w guest interrupt file. The stored copy
             * reaches the h/w at that point.
             *
             * TODO: once s/w guest interrupt files are supported, a vCPU using
             * one still needs its MSIs, so the h/w register will have to be
             * written for it too, pointing at an interrupt file Xen receives
             * them in on the vCPU's behalf.
             */
            if ( vimsic_state->vsfile_cpu != CPU_NONE )
                aplic_hw_write_reg(offset,
                                   aplic_msi_target_gen(target_vcpu, value));

            read_unlock(&vimsic_state->vsfile_lock);

            spin_unlock_irqrestore(&src->lock, flags);

            return true;
        }

        /* printk_once(), as a guest could otherwise flood the log. */
        printk_once(XENLOG_WARNING
                    "%pd: vAPLIC direct delivery mode isn't supported\n",
                    currd);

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
     * MSI delivery is the only supported mode, so the vAPLIC state to save
     * and restore is always the IMSIC one.
     */
    .ctxt_switch_from = imsic_ctxt_switch_from,
    .ctxt_switch_to = imsic_ctxt_switch_to,
    .move_irqs = imsic_migrate_vcpu,
};

int domain_vaplic_init(struct domain *d)
{
    struct vaplic *vaplic = xvzalloc(struct vaplic);
    unsigned int i;
    int rc;

    if ( !vaplic )
        return -ENOMEM;

    d->arch.vintc = &vaplic->vintc;
    d->arch.vintc->ops = &vintc_ops;
    d->arch.vintc->init_ops = &init_ops;

    vaplic->regs.domaincfg = APLIC_DOMAINCFG_RO;

    /*
     * APLIC source 0 is reserved; sources are numbered
     * 1..guest_aplic_num_sources and used directly as indices into used_irqs.
     * Size the bitmap to guest_aplic_num_sources + 1 so the highest source has
     * a valid slot (index 0 stays unused). Without the +1,
     * vintc_reserve_virq() can't record the top source, so
     * domain_vintc_deinit() never releases it.
     */
    d->arch.vintc->nr_virqs = guest_aplic_num_sources + 1;

    /* Slot 0 is unused: APLIC source numbering starts at 1 (see used_irqs). */
    vaplic->regs.sources = xvzalloc_array(struct vaplic_source,
                                          d->arch.vintc->nr_virqs);
    if ( !vaplic->regs.sources )
    {
        domain_vaplic_deinit(d);

        return -ENOMEM;
    }

    for ( i = 0; i < d->arch.vintc->nr_virqs; i++ )
        spin_lock_init(&vaplic->regs.sources[i].lock);

    vaplic->regs_start = GUEST_APLIC_S_BASE;
    vaplic->regs_size = APLIC_SIZE(d->max_vcpus);

    rc = register_mmio_handler(d, &vaplic_mmio_ops,
                               vaplic->regs_start, vaplic->regs_size);
    if ( rc )
        domain_vaplic_deinit(d);

    return rc;
}

void domain_vaplic_deinit(struct domain *d)
{
    struct vaplic *vaplic;

    if ( !d->arch.vintc )
        return;

    vaplic = to_vaplic(d);
    d->arch.vintc = NULL;
    xvfree(vaplic->regs.sources);
    xvfree(vaplic);
}
