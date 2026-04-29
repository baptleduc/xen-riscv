#include "libxl_internal.h"
#include "libxl_arch.h"
#include "libxl_libfdt_compat.h"

#include <stdbool.h>
#include <libfdt.h>
#include <assert.h>
#include <xen/device_tree_defs.h>

#define IRQ_S_EXT 9  /* Supervisor external interrupt, RISC-V spec */
#define PROP_INITRD_START "linux,initrd-start"
#define PROP_INITRD_END "linux,initrd-end"
#define FDT_MAX_SIZE (1 << 20)
#define DEFAULT_IMSIC_NUM_IDS 63
#define ALIGN_UP_TO_2MB(x)   (((x) + MB(2) - 1) & (~(MB(2) - 1)))
#define EXT_REGION_MIN_SIZE   xen_mk_ullong(0x0004000000) /* 64MB */

static struct arch_info {
    const char *guest_type;
    const char *timer_compat;
    const char *cpu_compat;
    const char *cpu_isa;
    const char *mmu_type;
} arch_info[] = {
    {"xen-3.0-riscv64", "riscv,timer", "riscv", "rv64imafdc_ssaia", "riscv,sv57"},
};

typedef uint32_t be32;

static int check_partial_fdt(libxl__gc *gc, void *fdt, size_t size)
{
    LOG(ERROR, "partial device tree not supported");

    return ERROR_FAIL;
}

static void debug_dump_fdt(libxl__gc *gc, void *fdt)
{
    int fd = -1, rc, r;

    const char *dtb = getenv("LIBXL_DEBUG_DUMP_DTB");

    if (!dtb) goto out;

    fd = open(dtb, O_CREAT|O_TRUNC|O_WRONLY, 0666);
    if (fd < 0) {
        LOGE(DEBUG, "cannot open %s for LIBXL_DEBUG_DUMP_DTB", dtb);
        goto out;
    }

    rc = libxl_write_exactly(CTX, fd, fdt, fdt_totalsize(fdt), dtb, "dtb");
    if (rc < 0) goto out;

out:
    if (fd >= 0) {
        r = close(fd);
        if (r < 0) LOGE(DEBUG, "failed to close DTB debug dump output");
    }
}

static const struct arch_info *get_arch_info(libxl__gc *gc,
                                             const struct xc_dom_image *dom)
{
    int i;

    for (i=0; i < ARRAY_SIZE(arch_info); i++) {
        const struct arch_info *info = &arch_info[i];
        if (!strcmp(dom->guest_type, info->guest_type))
            return info;
    }
    LOG(ERROR, "Unable to find arch FDT info for %s", dom->guest_type);
    return NULL;
}
static void set_cell(be32 **cellp, int size, uint64_t val)
{
    int cells = size;

    while (size--) {
        (*cellp)[size] = cpu_to_fdt32(val);
        val >>= 32;
    }

    (*cellp) += cells;
}

static void set_range(be32 **cellp,
                      int address_cells, int size_cells,
                      uint64_t address, uint64_t size)
{
    set_cell(cellp, address_cells, address);
    set_cell(cellp, size_cells, size);
}

static int fdt_property_regs(libxl__gc *gc, void *fdt,
                             unsigned addr_cells,
                             unsigned size_cells,
                             unsigned num_regs, ...)
{
    uint32_t regs[num_regs*(addr_cells+size_cells)];
    be32 *cells = &regs[0];
    int i;
    va_list ap;
    uint64_t base, size;

    va_start(ap, num_regs);
    for (i = 0 ; i < num_regs; i++) {
        base = addr_cells ? va_arg(ap, uint64_t) : 0;
        size = size_cells ? va_arg(ap, uint64_t) : 0;
        set_range(&cells, addr_cells, size_cells, base, size);
    }
    va_end(ap);

    return fdt_property(fdt, "reg", regs, sizeof(regs));
}

static int fdt_property_reg_placeholder(libxl__gc *gc, void *fdt,
                                        unsigned int addr_cells,
                                        unsigned int size_cells,
                                        unsigned int num_regs)
{
    uint32_t regs[num_regs * (addr_cells + size_cells)];
    be32 *cells = &regs[0];
    unsigned int i;

    for (i = 0; i < num_regs; i++)
        set_range(&cells, addr_cells, size_cells, 0, 0);

    return fdt_property(fdt, "reg", regs, sizeof(regs));
}

static int fdt_property_compat(libxl__gc *gc, void *fdt, unsigned nr_compat, ...)
{
    const char *compats[nr_compat];
    int i;
    size_t sz;
    va_list ap;
    char *compat, *p;

    va_start(ap, nr_compat);
    sz = 0;
    for (i = 0; i < nr_compat; i++) {
        const char *c = va_arg(ap, const char *);
        compats[i] = c;
        sz += strlen(compats[i]) + 1;
    }
    va_end(ap);

    p = compat = libxl__zalloc(gc, sz);
    for (i = 0; i < nr_compat; i++) {
        strcpy(p, compats[i]);
        p += strlen(compats[i]) + 1;
    }

    return fdt_property(fdt, "compatible", compat, sz);
}

static int make_root_properties(libxl__gc *gc,
                                const libxl_version_info *vers,
                                void *fdt)
{
    int res;

    res = fdt_property_string(fdt, "model", GCSPRINTF("XENVM-%d.%d",
                                                      vers->xen_version_major,
                                                      vers->xen_version_minor));
    if (res) return res;

    res = fdt_property_compat(gc, fdt, 2,
                              GCSPRINTF("xen,xenvm-%d.%d",
                                        vers->xen_version_major,
                                        vers->xen_version_minor),
                              "xen,xenvm");
    if (res) return res;

    res = fdt_property_cell(fdt, "#address-cells", GUEST_ROOT_ADDRESS_CELLS);
    if (res) return res;

    res = fdt_property_cell(fdt, "#size-cells", GUEST_ROOT_SIZE_CELLS);
    if (res) return res;

    return 0;
}

static int make_chosen_node(libxl__gc *gc, void *fdt, bool ramdisk,
                            libxl__domain_build_state *state,
                            const libxl_domain_build_info *info)
{
    int res;

    /* 1024 bit enough to mix Linux CRNG state several times */
    uint8_t seed[128];

    /* See linux Documentation/devicetree/... */
    res = fdt_begin_node(fdt, "chosen");
    if (res) return res;

    if (state->pv_cmdline) {
        LOG(DEBUG, "/chosen/bootargs = %s", state->pv_cmdline);
        res = fdt_property_string(fdt, "bootargs", state->pv_cmdline);
        if (res) return res;
    }

    if (ramdisk) {
        uint64_t dummy = 0;
        LOG(DEBUG, "/chosen adding placeholder linux,initrd properties");
        res = fdt_property(fdt, PROP_INITRD_START, &dummy, sizeof(dummy));
        if (res) return res;
        res = fdt_property(fdt, PROP_INITRD_END, &dummy, sizeof(dummy));
        if (res) return res;
    }

    res = libxl__random_bytes(gc, seed, sizeof(seed));
    if (res) return res;
    res = fdt_property(fdt, "rng-seed", seed, sizeof(seed));
    if (res) return res;

    res = fdt_end_node(fdt);
    if (res) return res;

    return 0;
}

static int make_cpus_node(libxl__gc *gc, void *fdt, const int nr_cpus,
                          const struct arch_info *ainfo)
{
    int res;
    uint64_t cpu;

    res = fdt_begin_node(fdt, "cpus");
    if (res) return res;

    res = fdt_property_cell(fdt, "#address-cells", 1);
    if (res) return res;

    res = fdt_property_cell(fdt, "#size-cells", 0);
    if (res) return res;

    /* QEMU RISC-V default timer frequency */
    res = fdt_property_cell(fdt, "timebase-frequency", 10000000);
    if (res) return res;

    for (cpu = 0; cpu < nr_cpus; cpu++) {
        const char *name;
        uint32_t phandle = 0;

        name = GCSPRINTF("cpu@%"PRIx64, cpu);

        res = fdt_begin_node(fdt, name);
        if (res) return res;

        res = fdt_property_string(fdt, "device_type", "cpu");
        if (res) return res;

        res = fdt_property_compat(gc, fdt, 1, ainfo->cpu_compat);
        if (res) return res;

        res = fdt_property_regs(gc, fdt, 1, 0, 1, cpu);
        if (res) return res;

        res = fdt_property_string(fdt, "status", "okay");
        if ( res )
            return res;

        res = fdt_property_string(fdt, "mmu-type", ainfo->mmu_type);
        if ( res )
            return res;

        res = fdt_property_string(fdt, "riscv,isa", ainfo->cpu_isa);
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

        res = fdt_generate_phandle(fdt, &phandle);
        if ( res )
            return res;

        res = fdt_property_u32(fdt, "phandle", phandle);
        if ( res )
            return res;

        /* end of interrupt-controller */
        res = fdt_end_node(fdt);
        if ( res )
            return res;

        res = fdt_end_node(fdt);
        if (res) return res;
    }

    res = fdt_end_node(fdt);
    if (res) return res;

    return 0;
}

static int make_memory_nodes(libxl__gc *gc, void *fdt,
                             const struct xc_dom_image *dom)
{
    int res, i;
    const char *name;
    const uint64_t bankbase[] = GUEST_RAM_BANK_BASES;

    for (i = 0; i < GUEST_RAM_BANKS; i++) {
        name = GCSPRINTF("memory@%"PRIx64, bankbase[i]);

        LOG(DEBUG, "Creating placeholder node /%s", name);

        res = fdt_begin_node(fdt, name);
        if (res) return res;

        res = fdt_property_string(fdt, "device_type", "memory");
        if (res) return res;

        res = fdt_property_regs(gc, fdt, GUEST_ROOT_ADDRESS_CELLS, GUEST_ROOT_SIZE_CELLS,
                                1, 0, 0);
        if (res) return res;

        res = fdt_end_node(fdt);
        if (res) return res;
    }

    return 0;
}

static int make_imsic_node(libxl__gc *gc, void *fdt, const int nr_cpus, const uint64_t imsic_base_addr, uint32_t *imsic_phandle_out)
{
    int res, cpu;
    uint32_t phandle;
    char buf[64];

    uint32_t *intr = libxl__zalloc(gc, sizeof(uint32_t) * 2 * nr_cpus);
    if (!intr) return ERROR_NOMEM;

    res = fdt_begin_node(fdt, "imsics");
    if (res) return res;

    res = fdt_property_string(fdt, "compatible", "riscv,imsics");
    if (res) return res;

    /*
     * Each vCPU gets one 4KB MMIO interrupt file in the IMSIC.
     * The region starts at imsic_base_addr and spans one page per vCPU:
     *   vCPU 0 -> imsic_base_addr + 0x0000
     *   vCPU 1 -> imsic_base_addr + 0x1000
     *   ...
     */
    res = fdt_property_regs(gc, fdt, GUEST_ROOT_ADDRESS_CELLS, GUEST_ROOT_SIZE_CELLS,
                            1, imsic_base_addr, (uint64_t)GUEST_IMSIC_MMIO_PAGE_SZ * nr_cpus);
    if (res) return res;

    /* <cpu_intc_phandle IRQ_S_EXT> for each vCPU */
    for (cpu = 0; cpu < nr_cpus; cpu++){
        uint32_t cpu_phandle = 0;
        snprintf(buf, sizeof(buf), "/cpus/cpu@%d/interrupt-controller", cpu);
        cpu_phandle = fdt_get_phandle(fdt, fdt_path_offset(fdt, buf));
        if (!cpu_phandle)
            return -FDT_ERR_NOTFOUND;
        intr[2 * cpu] = cpu_to_fdt32(cpu_phandle);
        intr[2 * cpu + 1] = cpu_to_fdt32(IRQ_S_EXT);
    }
    res = fdt_property(fdt, "interrupts-extended", intr, sizeof(uint32_t) * 2 * nr_cpus);
    if (res) return res;

    /*
    * TODO: Retrieve riscv,num-ids from the host IMSIC configuration.
    * Two approaches are possible:
    *   1. Read from dom0's device tree (/proc/device-tree/soc/imsics/riscv,num-ids)
    *   2. Expose it via xen_arch_domainconfig, as ARM does for clock_frequency.
    * For now, use a hardcoded default matching QEMU's aia=aplic+imsic configuration.
    */
    res = fdt_property_cell(fdt, "riscv,num-ids", DEFAULT_IMSIC_NUM_IDS);
    if (res) return res;

    res = fdt_property(fdt, "msi-controller", NULL, 0);
    if (res) return res;

    res = fdt_property_u32(fdt, "#msi-cells", 0);
    if (res) return res;

    res = fdt_property(fdt, "interrupt-controller", NULL, 0);
    if (res) return res;

    res = fdt_property_cell(fdt, "#interrupt-cells", 1);
    if (res) return res;

    res = fdt_generate_phandle(fdt, &phandle);
    if (res) return res;

    res = fdt_property_u32(fdt, "phandle", phandle);
    if (res) return res;

    *imsic_phandle_out = phandle;

    return fdt_end_node(fdt);

}

static int finalize_hypervisor_node(libxl__gc *gc, struct xc_dom_image *dom)
{
    void *fdt = dom->devicetree_blob;
    uint64_t region_size[GUEST_RAM_BANKS] = {0}, region_base[GUEST_RAM_BANKS],
        bankend[GUEST_RAM_BANKS];
    uint32_t regs[(GUEST_ROOT_ADDRESS_CELLS + GUEST_ROOT_SIZE_CELLS) *
                  (GUEST_RAM_BANKS + 1)];
    be32 *cells = &regs[0];
    const uint64_t bankbase[] = GUEST_RAM_BANK_BASES;
    const uint64_t banksize[] = GUEST_RAM_BANK_SIZES;
    unsigned int i, len, nr_regions = 0;
    libxl_dominfo info;
    int offset, rc;

    offset = fdt_path_offset(fdt, "/hypervisor");
    if (offset < 0)
        return offset;

    rc = libxl_domain_info(CTX, &info, dom->guest_domid);
    if (rc)
        return rc;

    if (info.gpaddr_bits > 64)
        return ERROR_INVAL;

    /*
     * Try to allocate separate 2MB-aligned extended regions from the first
     * and second RAM banks taking into the account the maximum supported
     * guest physical address space size and the amount of memory assigned
     * to the guest.
     */
    for (i = 0; i < GUEST_RAM_BANKS; i++) {
        region_base[i] = bankbase[i] +
            ALIGN_UP_TO_2MB((uint64_t)dom->rambank_size[i] << XC_PAGE_SHIFT);

        bankend[i] = ~0ULL >> (64 - info.gpaddr_bits);
        bankend[i] = min(bankend[i], bankbase[i] + banksize[i] - 1);
        if (bankend[i] > region_base[i])
            region_size[i] = bankend[i] - region_base[i] + 1;
    }

    /*
     * The region 0 for grant table space must be always present. If we managed
     * to allocate the extended regions then insert them as regions 1...N.
     */
    set_range(&cells, GUEST_ROOT_ADDRESS_CELLS, GUEST_ROOT_SIZE_CELLS,
              GUEST_GNTTAB_BASE, GUEST_GNTTAB_SIZE);

    for (i = 0; i < GUEST_RAM_BANKS; i++) {
        if (region_size[i] < EXT_REGION_MIN_SIZE)
            continue;

        LOG(DEBUG, "Extended region %u: %#"PRIx64"->%#"PRIx64"",
            nr_regions, region_base[i], region_base[i] + region_size[i]);

        set_range(&cells, GUEST_ROOT_ADDRESS_CELLS, GUEST_ROOT_SIZE_CELLS,
                  region_base[i], region_size[i]);
        nr_regions++;
    }

    if (!nr_regions)
        LOG(WARN, "The extended regions cannot be allocated, not enough space");

    len = sizeof(regs[0]) * (GUEST_ROOT_ADDRESS_CELLS + GUEST_ROOT_SIZE_CELLS) *
        (nr_regions + 1);

    return fdt_setprop(fdt, offset, "reg", regs, len);
}

static void finalise_one_node(libxl__gc *gc, void *fdt, const char *uname,
                              uint64_t base, uint64_t size)
{
    int node, res;
    const char *name = GCSPRINTF("%s@%"PRIx64, uname, base);

    node = fdt_path_offset(fdt, name);
    assert(node > 0);

    if (size == 0) {
        LOG(DEBUG, "Nopping out placeholder node %s", name);
        fdt_nop_node(fdt, node);
    } else {
        uint32_t regs[GUEST_ROOT_ADDRESS_CELLS+GUEST_ROOT_SIZE_CELLS];
        be32 *cells = &regs[0];

        LOG(DEBUG, "Populating placeholder node %s", name);

        set_range(&cells, GUEST_ROOT_ADDRESS_CELLS, GUEST_ROOT_SIZE_CELLS, base, size);

        res = fdt_setprop_inplace(fdt, node, "reg", regs, sizeof(regs));
        assert(!res);
    }
}

static int make_hypervisor_node(libxl__gc *gc, void *fdt,
                                const libxl_version_info *vers, const int nr_cpus)
{
    int res;
    be32 *intr;

    res = fdt_begin_node(fdt, "hypervisor");
    if (res) return res;

    res = fdt_property_compat(gc, fdt, 2,
                              GCSPRINTF("xen,xen-%d.%d",
                                        vers->xen_version_major,
                                        vers->xen_version_minor),
                              "xen,xen");
    if (res) return res;

    /*
     * reg 0 is a placeholder for grant table space, reg 1...N are
     * the placeholders for extended regions.
     */
    res = fdt_property_reg_placeholder(gc, fdt, GUEST_ROOT_ADDRESS_CELLS,
                                       GUEST_ROOT_SIZE_CELLS,
                                       GUEST_RAM_BANKS + 1);
    if (res) return res;

    /*
     * interrupts-extended: one <phandle irq> pair per vCPU, referencing
     * each vCPU's local interrupt controller with the event channel IRQ.
     * Xen delivers event channel upcalls to vCPUs, not pCPUs.
     */
    intr = libxl__zalloc(gc, sizeof(*intr) * 2 * nr_cpus);
    if ( !intr )
        return -ENOMEM;

    for (int i = 0; i < nr_cpus; i++) {
        char buf[64];
        uint32_t cpu_phandle;

        snprintf(buf, sizeof(buf), "/cpus/cpu@%d/interrupt-controller", i);
        cpu_phandle = fdt_get_phandle(fdt, fdt_path_offset(fdt, buf));
        if (!cpu_phandle)
            return -FDT_ERR_NOTFOUND;

        intr[2 * i]     = cpu_to_fdt32(cpu_phandle);
        intr[2 * i + 1] = cpu_to_fdt32(GUEST_EVTCHN_IRQ_ID);
    }

    res = fdt_property(fdt, "interrupts-extended", intr, 2 * nr_cpus * sizeof(*intr));
    if ( res )
        return res;

    res = fdt_end_node(fdt);

    return res;
}

static int libxl__prepare_dtb(libxl__gc *gc, libxl_domain_config *d_config,
                              libxl__domain_build_state *state,
                              struct xc_dom_image *dom)
{
    void *fdt = NULL;
    void *pfdt = NULL;
    int rc, res;
    size_t fdt_size = 0;
    int pfdt_size = 0;
    libxl_domain_build_info *const info = &d_config->b_info;
    uint32_t imsic_phandle;

    const libxl_version_info *vers;
    const struct arch_info *ainfo;

    vers = libxl_get_version_info(CTX);
    if (vers == NULL) return ERROR_FAIL;

    ainfo = get_arch_info(gc, dom);
    if (ainfo == NULL) return ERROR_FAIL;

    LOG(DEBUG, "constructing DTB for Xen version %d.%d guest",
        vers->xen_version_major, vers->xen_version_minor);

    if (info->device_tree) {
        LOG(DEBUG, " - Partial device tree provided: %s", info->device_tree);

        rc = libxl_read_file_contents(CTX, info->device_tree,
                                      &pfdt, &pfdt_size);
        if (rc) {
            LOGEV(ERROR, rc, "failed to read the partial device file %s",
                  info->device_tree);
            return ERROR_FAIL;
        }
        libxl__ptr_add(gc, pfdt);

        if (check_partial_fdt(gc, pfdt, pfdt_size))
            return ERROR_FAIL;
    }

/*
 * Call "call" handling FDT_ERR_*. Will either:
 * - loop back to retry_resize
 * - set rc and goto out
 * - fall through successfully
 *
 * On FDT_ERR_NOSPACE we start again from scratch rather than
 * realloc+libfdt_open_into because "call" may have failed half way
 * through a series of steps leaving the partial tree in an
 * inconsistent state, e.g. leaving a node open.
 */
#define FDT( call ) do {                                        \
    int fdt_res = (call);                                       \
    if (fdt_res == -FDT_ERR_NOSPACE && fdt_size < FDT_MAX_SIZE) \
        goto next_resize;                                       \
    else if (fdt_res < 0) {                                     \
        LOG(ERROR, "FDT: %s failed: %d = %s",                   \
            #call, fdt_res, fdt_strerror(fdt_res));             \
        rc = ERROR_FAIL;                                        \
        goto out;                                               \
    }                                                           \
} while(0)

    for (;;) {
next_resize:
        if (fdt_size) {
            fdt_size <<= 1;
            LOG(DEBUG, "Increasing FDT size to %zd and retrying", fdt_size);
        } else {
            fdt_size = 4096;
        }

        fdt = libxl__realloc(gc, fdt, fdt_size);

        FDT( fdt_create(fdt, fdt_size) );

        FDT( fdt_finish_reservemap(fdt) );

        FDT( fdt_begin_node(fdt, "") );

        FDT( make_root_properties(gc, vers, fdt) );
        FDT( make_chosen_node(gc, fdt, !!dom->modules[0].blob, state, info) );
        FDT( make_cpus_node(gc, fdt, info->max_vcpus, ainfo) );
        FDT( make_memory_nodes(gc, fdt, dom) );
        // FDT( make_timer_node(gc, fdt));
        FDT( make_imsic_node(gc, fdt, info->max_vcpus, state->imsic_base_addr, &imsic_phandle) );
        FDT( make_hypervisor_node(gc, fdt, vers, info->max_vcpus) );
    
        FDT( fdt_end_node(fdt) );

        FDT( fdt_finish(fdt) );
        break;
    }
#undef FDT

    LOG(DEBUG, "fdt total size %d", fdt_totalsize(fdt));

    res = xc_dom_devicetree_mem(dom, fdt, fdt_totalsize(fdt));
    if (res) {
        LOGE(ERROR, "xc_dom_devicetree_mem failed");
        rc = ERROR_FAIL;
        goto out;
    }

    rc = 0;

out:
    return rc;
}

/* TODO: Extend the function with appropriate code if necessary */
void libxl__arch_domain_create_info_setdefault(libxl__gc *gc,
                                               libxl_domain_create_info *c_info)
{
    assert(c_info->type != LIBXL_DOMAIN_TYPE_PV);
}

int libxl__arch_domain_build_info_setdefault(libxl__gc *gc,
                                             libxl_domain_build_info *b_info,
                                             const libxl_physinfo *physinfo)
{
    /* ACPI isn't supported on RISC-V yet */
    libxl_defbool_setdefault(&b_info->acpi, false);

    if (b_info->type != LIBXL_DOMAIN_TYPE_PV)
        return 0;

    LOG(DEBUG, "Converting build_info to PVH");

    /* Re-initialize type to PVH and all associated fields to defaults. */
    memset(&b_info->u, '\0', sizeof(b_info->u));
    b_info->type = LIBXL_DOMAIN_TYPE_INVALID;
    libxl_domain_build_info_init_type(b_info, LIBXL_DOMAIN_TYPE_PVH);

    return 0;
}

int libxl__arch_vnuma_build_vmemrange(libxl__gc *gc,
                                      uint32_t domid,
                                      libxl_domain_build_info *info,
                                      libxl__domain_build_state *state)
{
    LOGD(DEBUG, domid, "libxl__arch_vnuma_build_vmemrange not implemented");
    return 0;
}

int libxl__arch_domain_prepare_config(libxl__gc *gc,
                                      libxl_domain_config *d_config,
                                      struct xen_domctl_createdomain *config)
{
    LOG(DEBUG, "libxl__arch_domain_prepare_config not implemented");
    return 0;
}

int libxl__arch_domain_save_config(libxl__gc *gc,
                                   libxl_domain_config *d_config,
                                   libxl__domain_build_state *state,
                                   const struct xen_domctl_createdomain *config)
{
    state->imsic_base_addr = config->arch.imsic_base_addr;
    return 0;
}

int libxl__arch_domain_map_irq(libxl__gc *gc, uint32_t domid, int irq)
{
    LOGD(DEBUG, domid, "libxl__arch_domain_map_irq not implemented");
    return 0;
}

int libxl__arch_passthrough_mode_setdefault(libxl__gc *gc,
                                            uint32_t domid,
                                            libxl_domain_config *d_config,
                                            const libxl_physinfo *physinfo)
{
    LOGD(DEBUG, domid, "libxl__arch_passthrough_mode_setdefault not implemented");
    return 0;
}

int libxl__arch_domain_init_hw_description(libxl__gc *gc,
                                           libxl_domain_config *d_config,
                                           libxl__domain_build_state *state,
                                           struct xc_dom_image *dom)
{
    int rc;
    uint64_t val;
    const libxl_domain_build_info *info = &d_config->b_info;

    if (info->type != LIBXL_DOMAIN_TYPE_PVH) {
        LOG(ERROR, "Unsupported RISC-V guest type %s",
            libxl_domain_type_to_string(info->type));
        return ERROR_INVAL;
    }

    val = MASK_INSR(HVM_PARAM_CALLBACK_IRQ,
                    HVM_PARAM_CALLBACK_IRQ_TYPE_MASK);

    LOG(DEBUG, "EVTCHN PPI : %d", GUEST_EVTCHN_IRQ_ID);
    val |= GUEST_EVTCHN_IRQ_ID;
    rc = xc_hvm_param_set(dom->xch, dom->guest_domid, HVM_PARAM_CALLBACK_IRQ,
                          val);
    if (rc)
        return rc;

    rc = libxl__prepare_dtb(gc, d_config, state, dom);

    return rc;
}

int libxl__arch_domain_finalise_hw_description(libxl__gc *gc,
                                               uint32_t domid,
                                               libxl_domain_config *d_config,
                                               struct xc_dom_image *dom)
{
    void *fdt = dom->devicetree_blob;
    int i, res;
    const uint64_t bankbase[] = GUEST_RAM_BANK_BASES;

    /* initrd section */
    const struct xc_dom_seg *ramdisk = dom->modules[0].blob ?
        &dom->modules[0].seg : NULL;

    if (ramdisk) {
        int chosen;
        uint64_t val;

        /* Neither the fdt_path_offset() nor either of the
         * fdt_setprop_inplace() calls can fail. If they do then
         * make_chosen_node() (see above) has got something very
         * wrong.
         */
        chosen = fdt_path_offset(fdt, "/chosen");
        assert(chosen > 0);

        LOG(DEBUG, "/chosen updating initrd properties to cover "
            "%"PRIx64"-%"PRIx64,
            ramdisk->vstart, ramdisk->vend);

        val = cpu_to_fdt64(ramdisk->vstart);
        res = fdt_setprop_inplace(fdt, chosen, PROP_INITRD_START,
                                  &val, sizeof(val));
        assert(!res);

        val = cpu_to_fdt64(ramdisk->vend);
        res = fdt_setprop_inplace(fdt, chosen, PROP_INITRD_END,
                                  &val, sizeof(val));
        assert(!res);
    }

    res = finalize_hypervisor_node(gc, dom);
    if (res)
        return res;

    for (i = 0; i < GUEST_RAM_BANKS; i++) {
        const uint64_t size = (uint64_t)dom->rambank_size[i] << XC_PAGE_SHIFT;

        finalise_one_node(gc, fdt, "/memory", bankbase[i], size);
    }

    debug_dump_fdt(gc, fdt);

    return 0;
}

int libxl__arch_extra_memory(libxl__gc *gc,
                             const libxl_domain_build_info *info,
                             uint64_t *out)
{
    *out = LIBXL_MAXMEM_CONSTANT;
    return 0;
}

void libxl__arch_update_domain_config(libxl__gc *gc,
                                      libxl_domain_config *dst,
                                      const libxl_domain_config *src)
{
}

int libxl__arch_build_dom_finish(libxl__gc *gc,
                                 libxl_domain_build_info *info,
                                 struct xc_dom_image *dom,
                                 libxl__domain_build_state *state)
{
    return 0;
}

int libxl__arch_domain_create(libxl__gc *gc,
                              libxl_domain_config *d_config,
                              libxl__domain_build_state *state,
                              uint32_t domid)
{
    return 0;
}
