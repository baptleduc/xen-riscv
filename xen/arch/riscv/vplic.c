/* SPDX-License-Identifier: GPL-2.0-only */

#include <xen/fdt-domain-build.h>
#include <xen/fdt-kernel.h>
#include <xen/libfdt/libfdt.h>
#include <xen/macros.h>
#include <xen/sched.h>
#include <xen/xvmalloc.h>

#include <asm/guest-layout.h>
#include <asm/intc.h>
#include <asm/plic.h>

/*
 * Number of vPLIC interrupt contexts per hart: one for M-mode external
 * interrupts (IRQ_M_EXT) and one for S-mode external interrupts (IRQ_S_EXT).
 */
#define VPLIC_CNTXT_PER_HART 2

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

    /* Number of PLIC contexts (per-hart interrupt targets). */
    uint32_t num_contexts;
};

#define to_vplic(d) container_of(d->arch.vintc, struct vplic, vintc)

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

static const struct vintc_init_ops __initdata vplic_init_ops = {
    .make_domu_dt_node = vplic_make_domu_dt_node,
};

static const struct vintc_ops vplic_ops = {
    .vcpu_init        = vplic_vcpu_init,
    .ctxt_switch_from = vplic_ctxt_switch_from,
    .ctxt_switch_to   = vplic_ctxt_switch_to,
    .move_irqs        = vplic_move_irqs,
};

void domain_vplic_deinit(struct domain *d)
{
    struct vplic *vplic;

    if ( !d->arch.vintc )
        return;

    vplic = to_vplic(d);
    d->arch.vintc = NULL;

    xvfree(vplic);
}

int domain_vplic_init(struct domain *d)
{
    struct vplic *vplic = xvzalloc(typeof(*vplic));

    if ( !vplic )
        return -ENOMEM;

    d->arch.vintc = &vplic->vintc;
    d->arch.vintc->ops = &vplic_ops;
    d->arch.vintc->init_ops = &vplic_init_ops;
    d->arch.vintc->nr_virqs = PLIC_MAX_DEVICES;

    vplic->d = d;
    vplic->num_contexts = d->max_vcpus * VPLIC_CNTXT_PER_HART;

    return 0;
}

/*
 * Local variables:
 * mode: C
 * c-file-style: "BSD"
 * c-basic-offset: 4
 * indent-tabs-mode: nil
 * End:
 */
