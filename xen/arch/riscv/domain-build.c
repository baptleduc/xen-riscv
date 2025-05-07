/* SPDX-License-Identifier: GPL-2.0-or-later */

#include <xen/fdt-domain-build.h>
#include <xen/fdt-kernel.h>
#include <xen/init.h>
#include <xen/fdt-kernel.h>
#include <xen/libfdt/libfdt.h>
#include <xen/sched.h>

#include <asm/cpufeature.h>
#include <asm/current.h>
#include <asm/guest_access.h>

int __init construct_domain(struct domain *d, struct kernel_info *kinfo)
{
    struct vcpu *v = d->vcpu[0];
    struct cpu_user_regs *regs = vcpu_guest_cpu_user_regs(v);

    BUG_ON(d->vcpu[0] == NULL);
    BUG_ON(v->is_initialised);

    kernel_load(kinfo);
    initrd_load(kinfo, copy_to_guest_phys);
    dtb_load(kinfo, copy_to_guest_phys);

    regs->sepc = kinfo->entry;

    /* Guest boot cpuid = 0 */
    regs->a0 = 0;
    regs->a1 = kinfo->dtb_paddr;

    for ( unsigned int i = 1; i < d->max_vcpus; i++ )
    {
        if ( vcpu_create(d, i) == NULL )
        {
            printk("Failed to allocate %pd v%d\n", d, i);
            break;
        }

        printk("Created vcpu %d for %pd\n", i, d);
    }

    domain_update_node_affinity(d);

    v->is_initialised = 1;
    clear_bit(_VPF_down, &v->pause_flags);

    return 0;
}

int __init make_cpus_node(const struct domain *d, void *fdt)
{
    int res;
    const struct dt_device_node *cpus = dt_find_node_by_path("/cpus");
    unsigned int cpu;
    u32 timebase_frequency;
    bool frequency_valid;
    uint32_t *next_phandle = &((struct domain *)d)->arch.next_phandle;

    dt_dprintk("Create cpus node\n");

    if ( !cpus )
    {
        dprintk(XENLOG_ERR, "Missing /cpus node in the device tree?\n");
        return -ENOENT;
    }

    frequency_valid = dt_property_read_u32(cpus, "timebase-frequency",
                                           &timebase_frequency);

    res = fdt_begin_node(fdt, "cpus");
    if ( res )
        return res;

    res = fdt_property_cell(fdt, "#address-cells", 1);
    if ( res )
        return res;

    res = fdt_property_cell(fdt, "#size-cells", 0);
    if ( res )
        return res;

    if ( frequency_valid )
        res = fdt_property_cell(fdt, "timebase-frequency", timebase_frequency);

    for ( cpu = 0; cpu < d->max_vcpus; cpu++ )
    {
        char buf[64];
        uint32_t reg = cpu_to_fdt32(cpu);

        snprintf(buf, sizeof(buf), "cpu@%u", cpu);
        res = fdt_begin_node(fdt, buf);
        if ( res )
            return res;

        res = fdt_property(fdt, "reg", &reg, sizeof(reg));
        if ( res )
            return res;

        res = fdt_property_string(fdt, "status", "okay");
        if ( res )
            return res;

        res = fdt_property_string(fdt, "compatible", "riscv");
        if ( res )
            return res;

        BUILD_BUG_ON((sizeof("riscv,") + sizeof_field(struct gstage_mode_desc, name) + 1) >= sizeof(buf));
        snprintf(buf, sizeof(buf), "riscv,%s", max_gstage_mode->name);
        res = fdt_property_string(fdt, "mmu-type", buf);
        if ( res )
            return res;

        res = fdt_property_string(fdt, "riscv,isa", guest_isa_str);
        if ( res )
            return res;

        res = fdt_property_string(fdt, "device_type", "cpu");
        if ( res )
            return res;

        res = fdt_begin_node(fdt, "interrupt-controller");
        if ( res )
            return res;

        res = fdt_property_string(fdt, "compatible", "riscv,cpu-intc");
        if ( res )
            return res;

        res = fdt_property_cell(fdt, "#interrupt-cells", 1);
        if ( res )
            return res;

        res = fdt_property(fdt, "interrupt-controller", NULL, 0);
        if ( res )
            return res;

        res = fdt_property_u32(fdt, "phandle", (*next_phandle)++);
        if ( res )
            return res;

        /* end of interrupt-controller */
        res = fdt_end_node(fdt);
        if ( res )
            return res;

        res = fdt_end_node(fdt);
        if ( res )
            return res;
    }

    res = fdt_end_node(fdt);

    return res;
}

int __init construct_hwdom(struct kernel_info *kinfo,
                           const struct dt_device_node *node)
{
    return -EOPNOTSUPP;
}

int __init make_timer_node(const struct kernel_info *kinfo)
{
    /* There is no need for timer node for RISC-V. */

    return 0;
}

int __init make_hypervisor_node(struct domain *d,
                                const struct kernel_info *kinfo,
                                int addrcells, int sizecells)
{
    return -EOPNOTSUPP;
}
