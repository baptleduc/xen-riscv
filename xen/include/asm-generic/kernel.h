/*
 * Kernel image loading.
 *
 * Copyright (C) 2011 Citrix Systems, Inc.
 */
#ifndef __ASM_GENERIC_KERNEL_H__
#define __ASM_GENERIC_KERNEL_H__

#include <xen/bootfdt.h>
#include <xen/device_tree.h>
#include <xen/sched.h>
#include <xen/types.h>

/*
 * List of possible features for dom0less domUs
 *
 * DOM0LESS_ENHANCED_NO_XS:  Notify the OS it is running on top of Xen. All the
 *                           default features (excluding Xenstore) will be
 *                           available. Note that an OS *must* not rely on the
 *                           availability of Xen features if this is not set.
 * DOM0LESS_XENSTORE:        Xenstore will be enabled for the VM. The
 *                           xenstore page allocation is done by Xen at
 *                           domain creation. This feature can't be
 *                           enabled without the DOM0LESS_ENHANCED_NO_XS.
 * DOM0LESS_XS_LEGACY        Xenstore will be enabled for the VM, the
 *                           xenstore page allocation will happen in
 *                           init-dom0less. This feature can't be enabled
 *                           without the DOM0LESS_ENHANCED_NO_XS.
 * DOM0LESS_ENHANCED:        Notify the OS it is running on top of Xen. All the
 *                           default features (including Xenstore) will be
 *                           available. Note that an OS *must* not rely on the
 *                           availability of Xen features if this is not set.
 * DOM0LESS_ENHANCED_LEGACY: Same as before, but using DOM0LESS_XS_LEGACY.
 */
#define DOM0LESS_ENHANCED_NO_XS  BIT(0, U)
#define DOM0LESS_XENSTORE        BIT(1, U)
#define DOM0LESS_XS_LEGACY       BIT(2, U)
#define DOM0LESS_ENHANCED_LEGACY (DOM0LESS_ENHANCED_NO_XS | DOM0LESS_XS_LEGACY)
#define DOM0LESS_ENHANCED        (DOM0LESS_ENHANCED_NO_XS | DOM0LESS_XENSTORE)

struct kernel_info {
    struct domain *d;

    void *fdt; /* flat device tree */
    paddr_t unassigned_mem; /* RAM not (yet) assigned to a bank */
    struct meminfo mem;
#ifdef CONFIG_STATIC_SHM
    struct shared_meminfo shm_mem;
#endif

    /* kernel entry point */
    paddr_t entry;

    /* grant table region */
    paddr_t gnttab_start;
    paddr_t gnttab_size;

    /* boot blob load addresses */
    const struct bootmodule *kernel_bootmodule, *initrd_bootmodule, *dtb_bootmodule;
    const char* cmdline;
    paddr_t dtb_paddr;
    paddr_t initrd_paddr;

    /* Enable uart emulation */
    bool vuart;

    /* Enable/Disable PV drivers interfaces */
    uint16_t dom0less_feature;

    /* Interrupt controller phandle */
    uint32_t phandle_intc;

    /* loader to use for this kernel */
    void (*load)(struct kernel_info *info);

    /* loader specific state */
    union {
        struct {
            paddr_t kernel_addr;
            paddr_t len;
#if defined(CONFIG_ARM_64) || defined(CONFIG_RISCV_64)
            paddr_t text_offset; /* 64-bit Image only */
#endif
            paddr_t start; /* Must be 0 for 64-bit Image */
        } zimage;
    };

    struct arch_kernel_info arch;
};

static inline struct membanks *kernel_info_get_mem(struct kernel_info *kinfo)
{
    return container_of(&kinfo->mem.common, struct membanks, common);
}

static inline const struct membanks *
kernel_info_get_mem_const(const struct kernel_info *kinfo)
{
    return container_of(&kinfo->mem.common, const struct membanks, common);
}

#ifndef KERNEL_INFO_SHM_MEM_INIT

#ifdef CONFIG_STATIC_SHM
#define KERNEL_INFO_SHM_MEM_INIT .shm_mem.common.max_banks = NR_SHMEM_BANKS,
#else
#define KERNEL_INFO_SHM_MEM_INIT
#endif

#endif /* KERNEL_INFO_SHM_MEM_INIT */

#ifndef KERNEL_INFO_INIT

#define KERNEL_INFO_INIT                        \
{                                               \
    .mem.common.max_banks = NR_MEM_BANKS,       \
    KERNEL_INFO_SHM_MEM_INIT                    \
}

#endif /* KERNEL_INFO_INIT */

/*
 * Probe the kernel to detemine its type and select a loader.
 *
 * Sets in info:
 *  ->type
 *  ->load hook, and sets loader specific variables ->zimage
 */
int kernel_probe(struct kernel_info *info, const struct dt_device_node *domain);

/*
 * Loads the kernel into guest RAM.
 *
 * Expects to be set in info when called:
 *  ->mem
 *  ->fdt
 *
 * Sets in info:
 *  ->entry
 *  ->dtb_paddr
 *  ->initrd_paddr
 */
void kernel_load(struct kernel_info *info);

int kernel_decompress(struct bootmodule *mod, uint32_t offset);

int kernel_zimage_probe(struct kernel_info *info, paddr_t addr, paddr_t size);

/*
 * uImage isn't really used nowadays thereby leave kernel_uimage_probe()
 * call here just for compatability with Arm code.
 */
#ifdef CONFIG_ARM
struct bootmodule;
int kernel_uimage_probe(struct kernel_info *info, struct bootmodule *mod);
#endif

#endif /*__ASM_GENERIC_KERNEL_H__ */

/*
 * Local variables:
 * mode: C
 * c-file-style: "BSD"
 * c-basic-offset: 4
 * indent-tabs-mode: nil
 * End:
 */
