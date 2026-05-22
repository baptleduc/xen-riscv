/* SPDX-License-Identifier: GPL-2.0-only */

#include <xen/bitops.h>
#include <xen/fdt-domain-build.h>
#include <xen/fdt-kernel.h>
#include <xen/libfdt/libfdt.h>
#include <xen/macros.h>
#include <xen/sched.h>
#include <xen/xvmalloc.h>

#include <asm/guest-layout.h>
#include <asm/intc.h>
#include <asm/irq.h>
#include <asm/mmio.h>
#include <asm/plic.h>
#include <asm/riscv_encoding.h>

/*
 * Number of vPLIC interrupt contexts per hart: one for M-mode external
 * interrupts (IRQ_M_EXT) and one for S-mode external interrupts (IRQ_S_EXT).
 */
#define VPLIC_CNTXT_PER_HART 2

#define VPLIC_CONTEXT_PER_HART_SHIFT ilog2(CONTEXT_SIZE)

/* Encode priority in 3 bits (range 0–7) */
#define PLIC_MAX_PRIORITY 7U

/* Byte size of the source-priority register region (4 bytes per source) */
#define PLIC_PRIORITY_REGION_SIZE(n) ((n) * PRIORITY_PER_ID)

/*
 * Byte size of the pending bitfield: one bit per source, rounded up to
 * a 32-bit word boundary.
 */
#define PLIC_PENDING_REGION_SIZE(n) \
    (DIV_ROUND_UP((n), PLIC_IRQS_PER_WORD) << PLIC_WORD_SHIFT)

/*
 * FDT_VPLIC_INT_CELLS: cells (32-bit words) per PLIC interrupt specifier.
 * FDT_VPLIC_IRQ_EXT_WORDS: words per interrupts-extended entry (phandle +
 * specifier).
 *
 * E.g. for a vCPU with an S-mode context only:
 *   interrupts-extended = <&cpu0intc IRQ_S_EXT>;
 */
#define FDT_VPLIC_INT_CELLS 1
#define FDT_VPLIC_IRQ_EXT_WORDS (1 + FDT_VPLIC_INT_CELLS)

struct vplic {
    struct vintc vintc;

    struct domain *d;

    /*
     * Number of 32-bit words to hold one enable/pending/claimed bit per
     * source.
     */
    unsigned int num_irq_word;

    /* Number of PLIC contexts (per-hart interrupt targets). */
    uint32_t num_contexts;
    /*
     * Total enable-bitmap words across all contexts
     * (num_irq_word * num_contexts).
     */
    uint32_t num_enables;
    /* Number of interrupt sources, including the reserved source 0. */
    uint32_t num_sources;

    /* vPLIC registers */
    uint32_t *source_priority;
    uint32_t *target_priority;
    uint32_t *pending;
    uint32_t *claimed;
    uint32_t *enable;
};

#define to_vplic(d) container_of(d->arch.vintc, struct vplic, vintc)

static inline bool addr_between(unsigned long addr, unsigned long base,
                                unsigned long num)
{
    return (addr >= base) && ((addr - base) < num);
}

/* PRIORITY region: one 32-bit priority register per source. */
static inline uint32_t *vplic_source_priority_slot(struct vplic *vplic,
                                                   unsigned long off)
{
    return &vplic->source_priority[(off - PRIORITY_BASE) / PRIORITY_PER_ID];
}

/* PENDING region: one bit per source, packed into 32-bit words. */
static inline uint32_t *vplic_pending_slot(struct vplic *vplic,
                                           unsigned long off)
{
    return &vplic->pending[(off - PENDING_BASE) >> PLIC_WORD_SHIFT];
}

/*
 * ENABLE region: per-context enable bitmap.  Returns NULL if the offset
 * addresses a word beyond this vPLIC's source count.  On success, *word_idx
 * (if non-NULL) receives the word index within the context, which the store
 * path needs to map changed bits back to IRQ numbers.
 */
static inline uint32_t *vplic_enable_slot(struct vplic *vplic,
                                          unsigned long off,
                                          unsigned int *word_idx)
{
    uint32_t ctx_id = (off - ENABLE_BASE) >> ENABLE_PER_HART_SHIFT;
    uint32_t w      = (off & (CONTEXT_ENABLE_BASE - 1)) >> PLIC_WORD_SHIFT;

    if ( w >= vplic->num_irq_word )
        return NULL;

    if ( word_idx )
        *word_idx = w;

    return &vplic->enable[ctx_id * vplic->num_irq_word + w];
}

/*
 * CONTEXT region: per-context threshold + claim/complete.  The returned
 * context id is also used directly as the target_priority[] index.
 */
static inline uint32_t vplic_context_id(unsigned long off)
{
    return (off - CONTEXT_BASE) >> VPLIC_CONTEXT_PER_HART_SHIFT;
}

static void cf_check vplic_ctxt_switch_from(struct vcpu *v)
{
    /*
     * For an emulated vPLIC, all state lives in the hypervisor's data
     * structures in memory — it's already "saved" by definition.
     */
}

static void cf_check vplic_ctxt_switch_to(struct vcpu *v)
{
    /*
     * For an emulated vPLIC, all state lives in the hypervisor's data
     * structures in memory — it's already "restored" by definition.
     */
}

static int cf_check vplic_vcpu_init(struct vcpu *v)
{
    /* Nothing to do */
    return 0;
}

static int __init cf_check vplic_make_domu_dt_node(struct kernel_info *kinfo)
{
    struct domain *d = kinfo->bd.d;
    void *fdt = kinfo->fdt;
    struct vintc *vintc = d->arch.vintc;
    const struct vplic *vplic = to_vplic(d);
    paddr_t plic_addr = GUEST_PLIC_BASE;
    paddr_t plic_size = PLIC_SIZE(vplic->num_contexts);
    const __be32 reg[] = {
        cpu_to_be32(plic_addr >> 32),
        cpu_to_be32(plic_addr),
        cpu_to_be32(plic_size >> 32),
        cpu_to_be32(plic_size),
    };
    static const char compat[] = "sifive,plic-1.0.0\0riscv,plic0";
    char vplic_name[128];
    __be32 *irq_ext;
    unsigned int cpu, pos = 0;
    int res;

    res = snprintf(vplic_name, sizeof(vplic_name), "/soc/plic@%x",
                   (unsigned int)plic_addr);
    if ( res >= sizeof(vplic_name) )
    {
        dprintk(XENLOG_DEBUG, "vplic name is truncated\n");
        return -ENOBUFS;
    }

    res = fdt_begin_node(fdt, vplic_name);
    if ( res )
        return res;

    res = fdt_property_cell(fdt, "phandle", kinfo->phandle_intc);
    if ( res )
        return res;

    /* riscv,ndev counts sources 1..N; nr_virqs includes reserved source 0. */
    res = fdt_property_cell(fdt, "riscv,ndev", vintc->nr_virqs - 1);
    if ( res )
        return res;

    res = fdt_property(fdt, "reg", reg, sizeof(reg));
    if ( res )
        return res;

    irq_ext = xvzalloc_array(__be32,
                             vplic->num_contexts * FDT_VPLIC_IRQ_EXT_WORDS);
    if ( !irq_ext )
        return -ENOMEM;

    for ( cpu = 0; cpu < d->max_vcpus; cpu++ )
    {
        char buf[64];
        uint32_t cpu_phandle;
        const uint32_t modes[] = { IRQ_M_EXT, IRQ_S_EXT };

        BUILD_BUG_ON(ARRAY_SIZE(modes) != VPLIC_CNTXT_PER_HART);

        snprintf(buf, sizeof(buf), "/cpus/cpu@%u/interrupt-controller", cpu);
        cpu_phandle = fdt_get_phandle(fdt, fdt_path_offset(fdt, buf));
        if ( !cpu_phandle )
        {
            xvfree(irq_ext);
            return -ENODEV;
        }

        for ( unsigned int m = 0; m < ARRAY_SIZE(modes); m++ )
        {
            irq_ext[pos++] = cpu_to_be32(cpu_phandle);
            irq_ext[pos++] = cpu_to_be32(modes[m]);
        }
    }

    res = fdt_property(fdt, "interrupts-extended", irq_ext,
                       vplic->num_contexts * FDT_VPLIC_IRQ_EXT_WORDS *
                       sizeof(*irq_ext));
    xvfree(irq_ext);
    if ( res )
        return res;

    res = fdt_property(fdt, "interrupt-controller", NULL, 0);
    if ( res )
        return res;

    res = fdt_property(fdt, "compatible", compat, sizeof(compat));
    if ( res )
        return res;

    res = fdt_property_cell(fdt, "#address-cells", 0);
    if ( res )
        return res;

    res = fdt_property_cell(fdt, "#interrupt-cells", FDT_VPLIC_INT_CELLS);
    if ( res )
        return res;

    return fdt_end_node(fdt);
}

static inline void vplic_move_irqs(struct vcpu *v)
{
    /*
     * PLIC interrupt delivery goes through Xen's software layer;
     * no physical affinity update is needed on vCPU migration.
     */
}

static uint32_t atomic_set_masked(uint32_t *a, uint32_t mask, uint32_t value)
{
    uint32_t old, new;

    do {
        old = read_atomic(a);
        new = (old & ~mask) | (value & mask);
    } while ( cmpxchg(a, old, new) != old );

    return old;
}

static void vplic_set_pending(struct vplic *vplic, int irq, bool level)
{
    atomic_set_masked(&vplic->pending[PLIC_IRQ_WORD(irq)],
                      PLIC_IRQ_MASK(irq), -!!level);
}

static void vplic_set_claimed(struct vplic *vplic, int irq, bool level)
{
    atomic_set_masked(&vplic->claimed[PLIC_IRQ_WORD(irq)],
                      PLIC_IRQ_MASK(irq), -!!level);
}

/*
 * Emulate a read of a context's CLAIM register: return the highest-priority
 * pending, enabled and not-yet-claimed IRQ for ctx_id, or 0 if none qualifies.
 */
static unsigned int vplic_claimed(const struct vplic *vplic,
                                  unsigned int ctx_id)
{
    unsigned int max_irq = 0;
    unsigned int max_prio = vplic->target_priority[ctx_id];
    unsigned int num_irq_in_word = PLIC_IRQS_PER_WORD;

    for ( unsigned int i = 0; i < vplic->num_irq_word; i++ )
    {
        uint32_t candidates =
            (vplic->pending[i] & ~vplic->claimed[i]) &
            vplic->enable[ctx_id * vplic->num_irq_word + i];

        if ( !candidates )
            continue;

        if ( i == (vplic->num_irq_word - 1) )
        {
            /*
             * If num_sources is not a multiple of PLIC_IRQS_PER_WORD, the
             * last word holds fewer IRQs.  Compute the actual count to avoid
             * out-of-bounds access into source_priority[].
             */
            num_irq_in_word = vplic->num_sources -
                              ((vplic->num_irq_word - 1) * PLIC_IRQS_PER_WORD);
        }

        for ( unsigned int j = 0; j < num_irq_in_word; j++ )
        {
            unsigned int irq = (i * PLIC_IRQS_PER_WORD) + j;
            uint32_t prio = vplic->source_priority[irq];
            bool enabled = candidates & BIT(j, U);

            if ( enabled && prio > max_prio )
            {
                max_irq = irq;
                max_prio = prio;
            }
        }
    }

    return max_irq;
}

static void vplic_update(const struct vplic *vplic)
{
    for ( unsigned int ctx_id = 0; ctx_id < vplic->num_contexts; ctx_id++ )
    {
        struct vcpu *vcpu;

        /* Even contexts are M-mode; guests run in VS mode so skip them */
        if ( !(ctx_id % VPLIC_CNTXT_PER_HART) )
            continue;

        vcpu = domain_vcpu(vplic->d, ctx_id / VPLIC_CNTXT_PER_HART);
        if ( !vcpu )
            continue;

        if ( vplic_claimed(vplic, ctx_id) )
            vcpu_set_interrupt(vcpu, IRQ_VS_EXT);
        else
            vcpu_unset_interrupt(vcpu, IRQ_VS_EXT);
    }
}

static int vplic_emulate_store(const struct vcpu *v, const mmio_info_t *info)
{
    struct vplic *vplic = to_vplic(v->domain);
    /* All offsets are relative to GUEST_PLIC_BASE. */
    unsigned long off = info->gpa - GUEST_PLIC_BASE;
    /* PLIC registers are 32-bit; the access width is checked by the caller. */
    uint32_t value = info->data;

    if ( addr_between(off, PRIORITY_BASE,
                      PLIC_PRIORITY_REGION_SIZE(vplic->num_sources)) )
    {
        *vplic_source_priority_slot(vplic, off) = value & PLIC_MAX_PRIORITY;
        vplic_update(vplic);
    }
    else if ( addr_between(off, PENDING_BASE,
                           PLIC_PENDING_REGION_SIZE(vplic->num_sources)) )
    {
        dprintk(XENLOG_ERR, "%s: invalid pending write: %#lx\n", __func__, off);
    }
    else if ( addr_between(off, ENABLE_BASE,
                           vplic->num_contexts * CONTEXT_ENABLE_BASE) )
    {
        unsigned int word_idx;
        uint32_t *slot = vplic_enable_slot(vplic, off, &word_idx);

        if ( slot )
        {
            uint32_t old_val = *slot;
            /* IRQ 0 is reserved; keep it permanently disabled. */
            uint32_t new_val = (word_idx == 0) ? (value & ~0x1u) : value;
            uint32_t xor_val = old_val ^ new_val;

            *slot = new_val;

            /*
             * Mirror each enable-bit change to the physical PLIC so that
             * hardware IRQs are only asserted when the guest has them enabled.
             */
            for_each_set_bit ( bit, xor_val )
            {
                unsigned int pirq = word_idx * PLIC_IRQS_PER_WORD + bit;

                if ( pirq == 0 || pirq >= vplic->d->arch.vintc->nr_virqs )
                    continue;

                if ( new_val & (1u << bit) )
                    irq_to_desc(pirq)->handler->enable(irq_to_desc(pirq));
                else
                    irq_to_desc(pirq)->handler->disable(irq_to_desc(pirq));
            }

            vplic_update(vplic);
        }
        else
            dprintk(XENLOG_ERR, "%s: invalid enable write: %#lx\n", __func__, off);
    }
    else if ( addr_between(off, CONTEXT_BASE,
                           vplic->num_contexts * CONTEXT_SIZE) )
    {
        uint32_t ctx_id  = vplic_context_id(off);
        uint32_t ctx_off = off & (CONTEXT_SIZE - 1);

        if ( ctx_off == CONTEXT_THRESHOLD )
        {
            vplic->target_priority[ctx_id] = value & PLIC_MAX_PRIORITY;
            vplic_update(vplic);
        }
        else if ( ctx_off == CONTEXT_CLAIM )
        {
            if ( value && value < vplic->num_sources )
            {
                unsigned int eoi_irq = value;

                vplic_set_claimed(vplic, eoi_irq, false);

                /*
                 * Guest completed the interrupt (PLIC EOI).  Write the
                 * physical PLIC complete to clear the active state so the
                 * device can re-assert if it is still pending.
                 */
                irq_to_desc(eoi_irq)->handler->end(irq_to_desc(eoi_irq));

                vplic_update(vplic);
            }
        }
        else
            dprintk(XENLOG_ERR, "%s: Invalid context write %#lx\n", __func__, off);
    }
    else
        dprintk(XENLOG_ERR, "%s: Invalid register write %#lx\n", __func__, off);

    return 0;
}

/*
 * Emulate a guest load.  PLIC registers are 32-bit, so the value stored in
 * info->data is zero-extended to the guest register width.
 */
static int vplic_emulate_load(const struct vcpu *v, mmio_info_t *info)
{
    struct vplic *vplic = to_vplic(v->domain);
    /* All offsets are relative to GUEST_PLIC_BASE */
    unsigned long off = info->gpa - GUEST_PLIC_BASE;

    if ( addr_between(off, PRIORITY_BASE,
                      PLIC_PRIORITY_REGION_SIZE(vplic->num_sources)) )
    {
        info->data = *vplic_source_priority_slot(vplic, off);
        return 0;
    }
    else if ( addr_between(off, PENDING_BASE,
                           PLIC_PENDING_REGION_SIZE(vplic->num_sources)) )
    {
        info->data = *vplic_pending_slot(vplic, off);
        return 0;
    }
    else if ( addr_between(off, ENABLE_BASE,
                           vplic->num_contexts * CONTEXT_ENABLE_BASE) )
    {
        const uint32_t *slot = vplic_enable_slot(vplic, off, NULL);

        if ( slot )
        {
            info->data = *slot;
            return 0;
        }
    }
    else if ( addr_between(off, CONTEXT_BASE,
                           vplic->num_contexts * CONTEXT_SIZE) )
    {
        unsigned int ctx_id  = vplic_context_id(off);
        unsigned int ctx_off = off & (CONTEXT_SIZE - 1);

        if ( ctx_off == CONTEXT_THRESHOLD )
        {
            info->data = vplic->target_priority[ctx_id];
            return 0;
        }
        else if ( ctx_off == CONTEXT_CLAIM )
        {
            unsigned int max_irq = vplic_claimed(vplic, ctx_id);

            if ( max_irq )
            {
                vplic_set_pending(vplic, max_irq, false);
                vplic_set_claimed(vplic, max_irq, true);
            }

            vplic_update(vplic);

            info->data = max_irq;
            return 0;
        }
    }

    dprintk(XENLOG_ERR, "%s: Invalid register read %#lx\n", __func__, off);

    return -EINVAL;
}

void cf_check vplic_irq_handler(int irq, void *dev_id)
{
    const struct irq_guest *info = dev_id;
    struct vplic *vplic;

    if ( !info )
        return;

    vplic = to_vplic(info->d);

    ASSERT(!(irq_to_desc(irq)->arch.type & IRQ_TYPE_EDGE_BOTH));

    /*
     * The physical IRQ has already been disabled by plic_guest_irq_ack()
     * before this handler runs.  Re-arming happens in vplic_emulate_store()
     * when the guest writes CONTEXT_CLAIM to signal EOI.
     */
    vplic_set_pending(vplic, info->virq, true);
    vplic_update(vplic);
}

static const struct vintc_init_ops __initdata vplic_init_ops = {
    .make_domu_dt_node = vplic_make_domu_dt_node,
};

static enum io_state cf_check vplic_mmio_read(struct vcpu *v,
                                              mmio_info_t *info)
{
    ASSERT(v == current);

    if ( info->len != sizeof(uint32_t) ||
         !IS_ALIGNED(info->gpa, sizeof(uint32_t)) )
    {
        gdprintk(XENLOG_DEBUG,
                 "VPLIC: unaligned/wrong-width read gpa=%"PRIpaddr" len=%u\n",
                 info->gpa, info->len);
        return IO_ABORT;
    }

    if ( vplic_emulate_load(v, info) )
        return IO_ABORT;

    return IO_HANDLED;
}

static enum io_state cf_check vplic_mmio_write(struct vcpu *v,
                                               const mmio_info_t *info)
{
    ASSERT(v == current);

    if ( info->len != sizeof(uint32_t) ||
         !IS_ALIGNED(info->gpa, sizeof(uint32_t)) )
    {
        gdprintk(XENLOG_DEBUG,
                 "VPLIC: unaligned/wrong-width write gpa=%"PRIpaddr" len=%u\n",
                 info->gpa, info->len);
        return IO_ABORT;
    }

    if ( vplic_emulate_store(v, info) )
        return IO_ABORT;

    return IO_HANDLED;
}

static const struct mmio_handler_ops vplic_mmio_ops = {
    .read  = vplic_mmio_read,
    .write = vplic_mmio_write,
};

static const struct vintc_ops vplic_ops = {
    .vcpu_init        = vplic_vcpu_init,
    .ctxt_switch_from = vplic_ctxt_switch_from,
    .ctxt_switch_to   = vplic_ctxt_switch_to,
    .move_irqs        = vplic_move_irqs,
    .irq_handler      = vplic_irq_handler,
};

void domain_vplic_deinit(struct domain *d)
{
    struct vplic *vplic;

    if ( !d->arch.vintc )
        return;

    vplic = to_vplic(d);
    d->arch.vintc = NULL;

    xvfree(vplic->source_priority);
    xvfree(vplic->target_priority);
    xvfree(vplic->pending);
    xvfree(vplic->claimed);
    xvfree(vplic->enable);
    xvfree(vplic);
}

int domain_vplic_init(struct domain *d)
{
    int rc = 0;
    struct vplic *vplic = xvzalloc(typeof(*vplic));

    BUILD_BUG_ON(CONTEXT_ENABLE_BASE & (CONTEXT_ENABLE_BASE - 1));

    if ( !vplic )
    {
        rc = -ENOMEM;
        goto out;
    }

    d->arch.vintc = &vplic->vintc;
    d->arch.vintc->ops = &vplic_ops;
    d->arch.vintc->init_ops = &vplic_init_ops;
    d->arch.vintc->nr_virqs = PLIC_MAX_DEVICES;

    vplic->d = d;
    vplic->num_sources  = d->arch.vintc->nr_virqs;
    vplic->num_irq_word = DIV_ROUND_UP(vplic->num_sources, PLIC_IRQS_PER_WORD);
    vplic->num_contexts = d->max_vcpus * VPLIC_CNTXT_PER_HART;
    vplic->num_enables  = vplic->num_irq_word * vplic->num_contexts;

    vplic->source_priority = xvzalloc_array(uint32_t, vplic->num_sources);
    vplic->target_priority = xvzalloc_array(uint32_t, vplic->num_contexts);
    vplic->pending         = xvzalloc_array(uint32_t, vplic->num_irq_word);
    vplic->claimed         = xvzalloc_array(uint32_t, vplic->num_irq_word);
    vplic->enable          = xvzalloc_array(uint32_t, vplic->num_enables);

    if ( !vplic->source_priority || !vplic->target_priority ||
         !vplic->pending || !vplic->claimed || !vplic->enable )
    {
        rc = -ENOMEM;
        goto fail;
    }

    register_mmio_handler(d, &vplic_mmio_ops,
                          GUEST_PLIC_BASE, PLIC_SIZE(vplic->num_contexts));

 out:
    return rc;

 fail:
    domain_vplic_deinit(d);
    return rc;
}

/*
 * Local variables:
 * mode: C
 * c-file-style: "BSD"
 * c-basic-offset: 4
 * indent-tabs-mode: nil
 * End:
 */
