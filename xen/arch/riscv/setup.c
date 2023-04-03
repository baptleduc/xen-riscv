#include <xen/bootfdt.h>
#include <xen/bug.h>
#include <xen/compile.h>
#include <xen/device_tree.h>
#include <xen/init.h>
#include <xen/mm.h>
#include <xen/percpu.h>
#include <xen/setup.h>
#include <xen/smp.h>
#include <xen/virtual_region.h>
#include <public/version.h>

#include <asm/early_printk.h>
#include <asm/traps.h>

/* Xen stack for bringing up the first CPU. */
unsigned char __initdata cpu0_boot_stack[STACK_SIZE]
    __aligned(STACK_SIZE);

static unsigned long fdt_paddr;

unsigned long boot_phys_offset;
unsigned long boot_cpu_id;

domid_t max_init_domid = 0;
struct bootinfo __initdata bootinfo;

unsigned long total_pages;

static void test_run_in_exception(struct cpu_user_regs *regs)
{
    early_printk("If you see this message, ");
    early_printk("run_in_exception_handler is most likely working\n");
}

static void test_macros_from_bug_h(void)
{
    run_in_exception_handler(test_run_in_exception);
    WARN();
    early_printk("If you see this message, ");
    early_printk("WARN is most likely working\n");
}

void arch_get_xen_caps(xen_capabilities_info_t *info)
{
    assert_failed("need to be implemented");
}

void __init noreturn start_xen(unsigned long bootcpu_id,
                               paddr_t dtb_addr)
{
    early_printk("Hello from C env\n");

    setup_initial_pagetables();

    fdt_paddr = dtb_addr;

    boot_cpu_id = bootcpu_id;

    device_tree_flattened = early_fdt_map(fdt_paddr);
    if ( !device_tree_flattened )
    {
        early_printk("wrong FDT\n");
        die();
    }

    enable_mmu();

    for ( ;; )
        asm volatile ("wfi");

    unreachable();
}

void __init noreturn cont_after_mmu_is_enabled(void)
{
    struct bootmodule *xen_bootmodule;
    size_t fdt_size;
    const char *cmdline;

    trap_init();

    test_macros_from_bug_h();

    percpu_init_areas();

    setup_virtual_regions(NULL, NULL);

    smp_clear_cpu_maps();

    /* Register Xen's load address as a boot module. */
    xen_bootmodule = add_boot_module(BOOTMOD_XEN,
                        (paddr_t)((unsigned long)_start + boot_phys_offset),
                        (paddr_t)(_end - _start), false);

    BUG_ON(!xen_bootmodule);

    fdt_size = boot_fdt_info(device_tree_flattened, fdt_paddr);

    cmdline = boot_fdt_cmdline(device_tree_flattened);
    printk("Command line: %s\n", cmdline);
    cmdline_parse(cmdline);

    early_printk("All set up\n");

    for ( ;; )
        asm volatile ("wfi");

    unreachable();
}
