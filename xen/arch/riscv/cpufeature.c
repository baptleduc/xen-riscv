/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Taken for Linux kernel v6.12-rc3 and modified by
 * Oleksii Kurochko <oleksii.kurochko@gmail.com>:
 *
 * - Drop unconditional setting of {RISCV_ISA_EXT_ZICSR,
 *   RISCV_ISA_EXT_ZIFENCEI, RISCV_ISA_EXT_ZICNTR, RISCV_ISA_EXT_ZIHPM} as they
 *   are now part of the riscv,isa string.
 * - Remove saving of the ISA for each CPU, only the common available ISA is
 *   saved.
 * - Remove ACPI-related code as ACPI is not supported by Xen.
 * - Drop handling of elf_hwcap, since Xen does not provide hwcap to
 *   userspace.
 * - Replace of_cpu_device_node_get() API, which is not available in Xen,
 *   with a combination of dt_for_each_child_node(), dt_device_type_is_equal(),
 *   and dt_get_cpuid_from_node() to retrieve cpuid and riscv,isa in
 *   riscv_fill_hwcap_from_isa_string().
 * - Rename arguments of __RISCV_ISA_EXT_DATA() from _name to ext_name, and
 *   _id to ext_id for clarity.
 * - Replace instances of __RISCV_ISA_EXT_DATA with RISCV_ISA_EXT_DATA.
 * - Replace instances of __riscv_isa_extension_available with
 *   riscv_isa_extension_available for consistency.
 * - Redefine RISCV_ISA_EXT_DATA() to work only with ext_name and ext_id,
 *   as other fields are not used in Xen currently.
 * - Add check of first 4 letters of riscv,isa string to
 *   riscv_isa_parse_string() as Xen doesn't do this check before so it is
 *   necessary to check correctness of riscv,isa string. ( it should start with
 *   rv{32,64} with taking into account upper and lower case of "rv").
 * - Drop an argument of riscv_fill_hwcap() and riscv_fill_hwcap_from_isa_string()
 *   as it isn't used, at the moment.
 * - s/pr_info/printk.
 * - Apply Xen coding style.
 *
 * Copyright (C) 2015 ARM Ltd.
 * Copyright (C) 2017 SiFive
 * Copyright (C) 2024 Vates
 */

#include <xen/acpi.h>
#include <xen/bitmap.h>
#include <xen/ctype.h>
#include <xen/device_tree.h>
#include <xen/errno.h>
#include <xen/init.h>
#include <xen/lib.h>
#include <xen/sections.h>

#include <asm/cpufeature.h>

struct riscv_isa_ext_data {
    const unsigned int id;
    const char *name;
};

#define RISCV_ISA_EXT_DATA(ext_name, ext_id)    \
{                                               \
    .id = ext_id,                               \
    .name = #ext_name,                          \
}

/* Host ISA bitmap */
static __read_mostly DECLARE_BITMAP(riscv_isa, RISCV_ISA_EXT_MAX);

static int __init dt_get_cpuid_from_node(const struct dt_device_node *cpu)
{
    const __be32 *prop;
    unsigned int reg_len;

    if ( dt_n_size_cells(cpu) != 0 )
        printk("cpu node `%s`: #size-cells %d\n",
               dt_node_full_name(cpu), dt_n_size_cells(cpu));

    prop = dt_get_property(cpu, "reg", &reg_len);
    if ( !prop )
    {
        printk("cpu node `%s`: has no reg property\n", dt_node_full_name(cpu));
        return -EINVAL;
    }

    if ( reg_len < dt_cells_to_size(dt_n_addr_cells(cpu)) )
    {
        printk("cpu node `%s`: reg property too short\n",
               dt_node_full_name(cpu));
        return -EINVAL;
    }

    return dt_read_paddr(prop, dt_n_addr_cells(cpu));
}

/*
 * The canonical order of ISA extension names in the ISA string is defined in
 * chapter 27 of the unprivileged specification.
 *
 * Ordinarily, for in-kernel data structures, this order is unimportant but
 * isa_ext_arr defines the order of the ISA string in /proc/cpuinfo.
 *
 * The specification uses vague wording, such as should, when it comes to
 * ordering, so for our purposes the following rules apply:
 *
 * 1. All multi-letter extensions must be separated from other extensions by an
 *    underscore.
 *
 * 2. Additional standard extensions (starting with 'Z') must be sorted after
 *    single-letter extensions and before any higher-privileged extensions.
 *
 * 3. The first letter following the 'Z' conventionally indicates the most
 *    closely related alphabetical extension category, IMAFDQLCBKJTPVH.
 *    If multiple 'Z' extensions are named, they must be ordered first by
 *    category, then alphabetically within a category.
 *
 * 3. Standard supervisor-level extensions (starting with 'S') must be listed
 *    after standard unprivileged extensions.  If multiple supervisor-level
 *    extensions are listed, they must be ordered alphabetically.
 *
 * 4. Standard machine-level extensions (starting with 'Zxm') must be listed
 *    after any lower-privileged, standard extensions.  If multiple
 *    machine-level extensions are listed, they must be ordered
 *    alphabetically.
 *
 * 5. Non-standard extensions (starting with 'X') must be listed after all
 *    standard extensions. If multiple non-standard extensions are listed, they
 *    must be ordered alphabetically.
 *
 * An example string following the order is:
 *    rv64imadc_zifoo_zigoo_zafoo_sbar_scar_zxmbaz_xqux_xrux
 *
 * New entries to this struct should follow the ordering rules described above.
 */
const struct riscv_isa_ext_data riscv_isa_ext[] = {
    RISCV_ISA_EXT_DATA(i, RISCV_ISA_EXT_i),
    RISCV_ISA_EXT_DATA(m, RISCV_ISA_EXT_m),
    RISCV_ISA_EXT_DATA(a, RISCV_ISA_EXT_a),
    RISCV_ISA_EXT_DATA(f, RISCV_ISA_EXT_f),
    RISCV_ISA_EXT_DATA(d, RISCV_ISA_EXT_d),
    RISCV_ISA_EXT_DATA(q, RISCV_ISA_EXT_q),
    RISCV_ISA_EXT_DATA(h, RISCV_ISA_EXT_h),
    RISCV_ISA_EXT_DATA(zicntr, RISCV_ISA_EXT_ZICNTR),
    RISCV_ISA_EXT_DATA(zicsr, RISCV_ISA_EXT_ZICSR),
    RISCV_ISA_EXT_DATA(zifencei, RISCV_ISA_EXT_ZIFENCEI),
    RISCV_ISA_EXT_DATA(zihintpause, RISCV_ISA_EXT_ZIHINTPAUSE),
    RISCV_ISA_EXT_DATA(zihpm, RISCV_ISA_EXT_ZIHPM),
    RISCV_ISA_EXT_DATA(zbb, RISCV_ISA_EXT_ZBB),
    RISCV_ISA_EXT_DATA(smaia, RISCV_ISA_EXT_SMAIA),
    RISCV_ISA_EXT_DATA(ssaia, RISCV_ISA_EXT_SSAIA),
};

static const struct riscv_isa_ext_data required_extensions[] = {
    RISCV_ISA_EXT_DATA(zbb, RISCV_ISA_EXT_ZBB),
    RISCV_ISA_EXT_DATA(zihintpause, RISCV_ISA_EXT_ZIHINTPAUSE),
};

static const size_t riscv_isa_ext_count = ARRAY_SIZE(riscv_isa_ext);

static void __init match_isa_ext(const char *name, const char *name_end, unsigned long *bitmap)
{
    for ( int i = 0; i < riscv_isa_ext_count; i++ )
    {
        const struct riscv_isa_ext_data *ext = &riscv_isa_ext[i];

        if ( (name_end - name == strlen(ext->name)) &&
             !strncasecmp(name, ext->name, name_end - name) )
        {
            set_bit(ext->id, bitmap);
            break;
        }
    }
}

static int __init riscv_isa_parse_string(const char *isa, unsigned long *out_bitmap)
{
    if ( isa[0] != 'r' && isa[0] != 'R' )
        return -EINVAL;

    if ( isa[1] != 'v' && isa[1] != 'V' )
        return -EINVAL;

    if ( isa[2] != '3' && isa[3] != '2' &&
         isa[2] != '6' && isa[3] != '4' )
        return -EINVAL;

    isa += 4;

    while ( *isa )
    {
        const char *ext = isa++;
        const char *ext_end = isa;
        bool ext_err = false;

        switch ( *ext )
        {
        case 'x':
        case 'X':
            if ( acpi_disabled )
                printk_once("Vendor extensions are ignored in riscv,isa."
                            "Use riscv,isa-extensions instead\n");
            /*
             * To skip an extension, we find its end.
             * As multi-letter extensions must be split from other multi-letter
             * extensions with an "_", the end of a multi-letter extension will
             * either be the null character or the "_" at the start of the next
             * multi-letter extension.
             */
            for ( ; *isa && *isa != '_'; ++isa)
                ;
            ext_err = true;
            break;
        case 's':
            /*
             * Workaround for invalid single-letter 's' & 'u' (QEMU).
             * No need to set the bit in riscv_isa as 's' & 'u' are
             * not valid ISA extensions. It works unless the first
             * multi-letter extension in the ISA string begins with
             * "Su" and is not prefixed with an underscore.
             */
            if ( ext[-1] != '_' && ext[1] == 'u' )
            {
                ++isa;
                ext_err = true;
                break;
            }
            fallthrough;
        case 'S':
        case 'z':
        case 'Z':
            /*
             * Before attempting to parse the extension itself, we find its end.
             * As multi-letter extensions must be split from other multi-letter
             * extensions with an "_", the end of a multi-letter extension will
             * either be the null character or the "_" at the start of the next
             * multi-letter extension.
             *
             * Next, as the extensions version is currently ignored, we
             * eliminate that portion. This is done by parsing backwards from
             * the end of the extension, removing any numbers. This may be a
             * major or minor number however, so the process is repeated if a
             * minor number was found.
             *
             * ext_end is intended to represent the first character *after* the
             * name portion of an extension, but will be decremented to the last
             * character itself while eliminating the extensions version number.
             * A simple re-increment solves this problem.
             */
            for ( ; *isa && *isa != '_'; ++isa)
                if ( unlikely(!isalnum(*isa)) )
                    ext_err = true;

            ext_end = isa;
            if ( unlikely(ext_err) )
                break;

            if ( !isdigit(ext_end[-1]) )
                break;

            while ( isdigit(*--ext_end) )
                ;

            if ( tolower(ext_end[0]) != 'p' || !isdigit(ext_end[-1]) )
            {
                ++ext_end;
                break;
            }

            while ( isdigit(*--ext_end) )
                ;

            ++ext_end;
            break;
        default:
            /*
             * Things are a little easier for single-letter extensions, as they
             * are parsed forwards.
             *
             * After checking that our starting position is valid, we need to
             * ensure that, when isa was incremented at the start of the loop,
             * that it arrived at the start of the next extension.
             *
             * If we are already on a non-digit, there is nothing to do. Either
             * we have a multi-letter extension's _, or the start of an
             * extension.
             *
             * Otherwise we have found the current extension's major version
             * number. Parse past it, and a subsequent p/minor version number
             * if present. The `p` extension must not appear immediately after
             * a number, so there is no fear of missing it.
             *
             */
            if ( unlikely(!isalpha(*ext)) )
            {
                ext_err = true;
                break;
            }

            if ( !isdigit(*isa) )
                break;

            while ( isdigit(*++isa) )
                ;

            if ( tolower(*isa) != 'p' )
                break;

            if ( !isdigit(*++isa) )
            {
                --isa;
                break;
            }

            while ( isdigit(*++isa) )
                ;

            break;
        }

        /*
         * The parser expects that at the start of an iteration isa points to the
         * first character of the next extension. As we stop parsing an extension
         * on meeting a non-alphanumeric character, an extra increment is needed
         * where the succeeding extension is a multi-letter prefixed with an "_".
         */
        if ( *isa == '_' )
            ++isa;

        if ( unlikely(ext_err) )
            continue;

        match_isa_ext(ext, ext_end, out_bitmap);
    }

    return 0;
}

static int __init riscv_fill_hwcap_from_ext_list(void)
{
    const struct dt_device_node *cpus = dt_find_node_by_path("/cpus");
    const struct dt_device_node *cpu;

    if ( !cpus )
    {
        printk("Missing /cpus node in the device tree?\n");
        return -EINVAL;
    }

    dt_for_each_child_node(cpus, cpu)
    {
        const char *isa;
        int cpuid = 0;

        if ( !dt_device_type_is_equal(cpu, "cpu") )
            continue;

        cpuid = dt_get_cpuid_from_node(cpu);
        if ( cpuid < 0 )
            continue;

        if ( cpuid >= NR_CPUS )
        {
            printk_once("%s: dts has more cpu than NR_CPUs\n", __func__);
            continue;
        }

        if ( dt_property_read_string(cpu, "riscv,isa-extensions", &isa) )
        {
            printk("Unable to find \"riscv,isa-extensions\" devicetree entry "
                   "for cpu%d\n", cpuid);
            continue;
        }
        else
            printk("riscv,isa-extensions isnt supported\n");
    }

    return -EOPNOTSUPP;
}

static void __init riscv_fill_hwcap_from_isa_string(void)
{
    const char *isa;
    const struct dt_device_node *cpus = dt_find_node_by_path("/cpus");
    const struct dt_device_node *cpu;
    int cpuid = 0;

    if ( !acpi_disabled )
        panic("%s should be updated correspondingly to support ACPI\n", __func__);

    if ( !cpus )
    {
        printk("Missing /cpus node in the device tree?\n");
        return;
    }

    dt_for_each_child_node(cpus, cpu)
    {
        DECLARE_BITMAP(this_isa, RISCV_ISA_EXT_MAX);

        if ( !dt_device_type_is_equal(cpu, "cpu") )
            continue;

        cpuid = dt_get_cpuid_from_node(cpu);
        if ( cpuid < 0 )
            continue;

        if ( cpuid >= NR_CPUS )
        {
            printk_once("%s: dts has more cpu than NR_CPUs\n", __func__);
            continue;
        }

        if ( acpi_disabled )
        {
            if ( dt_property_read_string(cpu, "riscv,isa", &isa) )
            {
                printk("Unable to find \"riscv,isa\" devicetree entry\n");
                continue;
            }
        } else
            panic("there is no support for ACPI\n");

        riscv_isa_parse_string(isa, this_isa);

        if ( bitmap_empty(riscv_isa, RISCV_ISA_EXT_MAX) )
            bitmap_copy(riscv_isa, this_isa, RISCV_ISA_EXT_MAX);
        else
            bitmap_and(riscv_isa, riscv_isa, this_isa, RISCV_ISA_EXT_MAX);
    }
}

bool riscv_isa_extension_available(const unsigned long *isa_bitmap, int bit)
{
    const unsigned long *bmap = (isa_bitmap) ? isa_bitmap : riscv_isa;

    if (bit >= RISCV_ISA_EXT_MAX)
        return false;

    return test_bit(bit, bmap) ? true : false;
}

void __init riscv_fill_hwcap(void)
{
    unsigned int i;
    size_t req_extns_amount = ARRAY_SIZE(required_extensions);
    bool all_extns_available = true;

    if ( !acpi_disabled )
        riscv_fill_hwcap_from_isa_string();
    else {
        int ret = riscv_fill_hwcap_from_ext_list();

        if ( ret )
        {
            printk("Falling back to deprecated \"riscv,isa\"\n");
            riscv_fill_hwcap_from_isa_string();
        }
    }

    for ( i = 0; i < req_extns_amount; i++ )
    {
        const struct riscv_isa_ext_data ext = required_extensions[i];

        if ( !riscv_isa_extension_available(NULL, ext.id) )
        {
            printk("Xen requires extenstion: %s\n", ext.name);
            all_extns_available = false;
        }
    }

    if ( !all_extns_available )
        panic("Look why the extenstions above are needed in booting.txt\n");
}
