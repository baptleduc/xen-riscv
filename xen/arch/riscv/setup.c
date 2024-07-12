/* SPDX-License-Identifier: GPL-2.0-only */

#include <xen/bug.h>
#include <xen/compile.h>
#include <xen/device_tree.h>
#include <xen/init.h>
#include <xen/mm.h>
#include <xen/shutdown.h>

#include <public/version.h>

#include <asm/early_printk.h>
#include <asm/sbi.h>
#include <asm/smp.h>
#include <asm/traps.h>

void arch_get_xen_caps(xen_capabilities_info_t *info)
{
    BUG_ON("unimplemented");
}

/* Xen stack for bringing up the first CPU. */
unsigned char __initdata cpu0_boot_stack[STACK_SIZE]
    __aligned(STACK_SIZE);

#ifdef CONFIG_SELF_TESTS
static void test_run_in_exception(const struct cpu_user_regs *regs)
{
    printk("If you see this message, ");
    printk("run_in_exception_handler is most likely working\n");
}

static void test_macros_from_bug_h(void)
{
    run_in_exception_handler(test_run_in_exception);
    WARN();
    printk("If you see this message, ");
    printk("WARN is most likely working\n");
}
#endif

void __init noreturn start_xen(unsigned long bootcpu_id,
                               paddr_t dtb_addr)
{
    remove_identity_mapping();

    set_processor_id(0);

    set_cpuid_to_hartid(0, bootcpu_id);

    trap_init();

    sbi_init();

#ifdef CONFIG_SELF_TESTS
    test_macros_from_bug_h();
#endif

    setup_fixmap_mappings();

    device_tree_flattened = early_fdt_map(dtb_addr);
    if ( !device_tree_flattened )
        panic("Invalid device tree blob at physical address %#lx. The DTB must be 8-byte aligned and must not exceed %lld bytes in size.\n\n"
              "Please check your bootloader.\n",
              dtb_addr, BOOT_FDT_VIRT_SIZE);

    printk("All set up\n");

    machine_halt();
}
