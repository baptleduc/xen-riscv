/*
 * xen/arch/riscv/imsic.c
 *
 * RISC-V Incoming MSI Controller support
 *
 * (c) 2023 Microchip Technology Inc.
 *
 */

#include <xen/init.h>
#include <xen/errno.h>
#include <xen/percpu.h>
#include <xen/sched.h>
#include <xen/spinlock.h>
#include <xen/bitops.h>
#include <xen/bitmap.h>
#include <xen/vmap.h>
#include <xen/cpumask.h>
#include <xen/libfdt/libfdt.h>
#include <xen/iocap.h>

#include <asm/imsic.h>

#define IMSIC_DISABLE_EIDELIVERY	0
#define IMSIC_ENABLE_EIDELIVERY		1
#define IMSIC_DISABLE_EITHRESHOLD	1
#define IMSIC_ENABLE_EITHRESHOLD	0

#define imsic_csr_write(__c, __v)	\
do {					\
    csr_write(CSR_SISELECT, __c);	\
    csr_write(CSR_SIREG, __v);	\
} while (0)

#define imsic_csr_read(__c)		\
({					\
    unsigned long __v;		\
    csr_write(CSR_SISELECT, __c);	\
    __v = csr_read(CSR_SIREG);	\
    __v;				\
})

#define imsic_csr_set(__c, __v)		\
do {					\
    csr_write(CSR_SISELECT, __c);	\
    csr_set(CSR_SIREG, __v);	\
} while (0)

#define imsic_csr_clear(__c, __v)	\
do {					\
    csr_write(CSR_SISELECT, __c);	\
    csr_clear(CSR_SIREG, __v);	\
} while (0)

struct imsic_config imsic_cfg;
static spinlock_t pool_lock;
static int domain_id_pool[IMSIC_GEILEN] = {[0 ... IMSIC_GEILEN-1] = -1};

int imsic_register_domain(const struct domain *d) {
    spin_lock(&pool_lock);
    for(int i = 0; i < IMSIC_GEILEN; i++) {
        if(domain_id_pool[i] == -1) {
            domain_id_pool[i] = d->domain_id;
            spin_unlock(&pool_lock);
            return 0;
        } 
    }
    spin_unlock(&pool_lock);
    return -ENODEV;
}

int imsic_get_guest_interrupt_file(const struct domain *d) {
    spin_lock(&pool_lock);
    for(int i = 0; i < IMSIC_GEILEN; i++) {
        if(domain_id_pool[i] == d->domain_id) {
            spin_unlock(&pool_lock);
            return i + 1;
        }
    }
    spin_unlock(&pool_lock);
    return -ENODEV;
}

int imsic_unregister_domain(const struct domain *d) {
    spin_lock(&pool_lock);
    for(int i = 0; i < IMSIC_GEILEN; i++) {
        if(domain_id_pool[i] == d->domain_id) {
            domain_id_pool[i] = -1;
            spin_unlock(&pool_lock);
            return 0;
        } 
    }
    spin_unlock(&pool_lock);
    return -ENODEV;
}

const struct imsic_config *imsic_get_config(void)
{
    return (const struct imsic_config*) &imsic_cfg;
}

int imsic_iomem_deny_access(struct domain *d) {
    int res;
    u32 cpu;
    vaddr_t paddr;
    paddr_t vaddr = imsic_cfg.paddr_start;
    uint64_t guest_offset = imsic_get_guest_interrupt_file(d) * IMSIC_MMIO_PAGE_SZ;

    for ( cpu = 0; cpu < d->max_vcpus; cpu++ ) {
        uint64_t hart_id = cpuid_to_hartid_map(d->vcpu[cpu]->processor);
        paddr = vaddr + (IMSIC_HART_OFFSET * hart_id) + guest_offset;

        res = iomem_permit_access(d, paddr_to_pfn(paddr),
                                paddr_to_pfn(PAGE_ALIGN(paddr + IMSIC_MMIO_PAGE_SZ - 1)));
        if ( res )
        {
            printk(XENLOG_ERR "Unable to permit to dom%d access to"
                " 0x%"PRIpaddr" - 0x%"PRIpaddr"\n",
                d->domain_id, paddr & PAGE_MASK, PAGE_ALIGN(paddr + IMSIC_MMIO_PAGE_SZ - 1));
            return res;
        }
        
        res = guest_physmap_add_entry(d, gaddr_to_gfn(vaddr + (IMSIC_MMIO_PAGE_SZ * cpu)),
            maddr_to_mfn(paddr),
            get_order_from_bytes(IMSIC_MMIO_PAGE_SZ),
            p2m_mmio_direct_c);
        if ( res < 0 )
        {
            printk(XENLOG_ERR
                   "Failed to map %"PRIpaddr" to the guest at%"PRIpaddr"\n",
                   paddr, vaddr + (IMSIC_MMIO_PAGE_SZ * cpu));
            return -EFAULT;
        }
    }

    return 0;

}

static int imsic_make_reg_property(
                    struct domain *d, 
                    void *fdt, 
                    const struct dt_device_node *imsic_node) {
    __be32 regs[4];

    regs[0] = __cpu_to_be32(imsic_cfg.paddr_start >> 32);
    regs[1] = __cpu_to_be32(imsic_cfg.paddr_start);
    regs[2] = __cpu_to_be32((IMSIC_MMIO_PAGE_SZ * d->max_vcpus) >> 32);
    regs[3] = __cpu_to_be32(IMSIC_MMIO_PAGE_SZ * d->max_vcpus);
    return fdt_property(fdt, "reg", regs, sizeof(regs));
}

static int imsic_set_interrupt_extended_prop(struct domain *d, void *fdt) {
    u32 len = 0, pos = 0, cpu, phandle, irq_ext[NR_CPUS*2];
    char buf[64];

    for ( cpu = 0; cpu < d->max_vcpus; cpu++ ) {
        snprintf(buf, sizeof(buf), "/cpus/cpu@%u/interrupt-controller", cpu);
        phandle = fdt_get_phandle(fdt, fdt_path_offset(fdt, buf));
        if (phandle  <= 0) {
            return phandle;
        }
        irq_ext[pos++] = cpu_to_be32(phandle);
        len += sizeof(u32);
        irq_ext[pos++] = cpu_to_be32(IRQ_S_EXT);
        len += sizeof(u32);
    }
    return fdt_property(fdt, "interrupts-extended", (void*)irq_ext, len);  
}

int imsic_make_dt_node(struct domain *d, void *fdt, const struct dt_device_node *imsic_node)
{
    u32 len;
    const void *data = NULL;
    int res = 0;

    res = fdt_begin_node(fdt, imsic_node->full_name);
    if (res)
        return res;

    data = dt_get_property(imsic_node, "compatible", &len);
    if (!data) {
        printk(XENLOG_ERR "%s: Can't find 'compatible' property\n", imsic_node->full_name);
        return -ENOENT;
    }
    res = fdt_property(fdt, "compatible", data, len);
    if (res)
        return res;

    res = imsic_make_reg_property(d, fdt, imsic_node);
    if (res)
        return res;

    res = imsic_set_interrupt_extended_prop(d, fdt);
    if (res)
        return res;

    data = dt_get_property(imsic_node, "riscv,num-ids", &len);
    if (!data) {
        printk(XENLOG_ERR "%s: Can't find 'riscv,num-ids' property\n", imsic_node->full_name);
        return -ENOENT;
    }
    res = fdt_property(fdt, "riscv,num-ids", data, len);
    if (res)
        return res;

    data = dt_get_property(imsic_node, "riscv,hart-index-bits", &len);
    if (data) {
        res = fdt_property(fdt, "riscv,hart-index-bits", data, len);
        if (res)
            return res;
    }

    res = fdt_property(fdt, "msi-controller", NULL, 0);
    if (res)
        return res;

    res = fdt_property_u32(fdt, "#msi-cells", 0);
    if (res)
        return res;

    res = fdt_property(fdt, "interrupt-controller", NULL, 0);
    if ( res )
        return res;

    data = dt_get_property(imsic_node, "#interrupt-cells", &len);
    if (!data) {
        printk(XENLOG_ERR "%s: Can't find '#interrupt-cells' property\n", imsic_node->full_name);
        return -ENOENT;
    }
    res = fdt_property(fdt, "#interrupt-cells", data, len);
    if (res)
        return res;

    res = fdt_generate_phandle(fdt, &imsic_cfg.phandle);
    if ( res )
        return res;

    res = fdt_property_cell(fdt, "phandle", imsic_cfg.phandle);
        if ( res )
            return res;

    return fdt_end_node(fdt);
}

int imsic_init(struct dt_device_node *node)
{
    int rc;
    uint64_t size;
    volatile uint32_t tmp;

    spin_lock_init(&pool_lock);

    /* Find number of parent interrupts */
    imsic_cfg.nr_parent_irqs = dt_number_of_irq(node);
    if (!imsic_cfg.nr_parent_irqs) {
        printk(XENLOG_ERR "%s: no parent irqs available\n", node->name);
        return -ENOENT;
    }

    /* Find number of guest index bits in MSI address */
    rc = dt_property_read_u32(node, "riscv,guest-index-bits",
                  &imsic_cfg.guest_index_bits);
    if (!rc)
        imsic_cfg.guest_index_bits = 0;
    tmp = BITS_PER_LONG - IMSIC_MMIO_PAGE_SHIFT;
    if (tmp < imsic_cfg.guest_index_bits) {
        printk(XENLOG_ERR "%s: guest index bits too big\n", node->name);
        return -ENOENT;
    }

    /* Find number of HART index bits */
    rc = dt_property_read_u32(node, "riscv,hart-index-bits",
                  &imsic_cfg.hart_index_bits);
    if (!rc) {
        /* Assume default value */
        imsic_cfg.hart_index_bits = fls(imsic_cfg.nr_parent_irqs);
        if (BIT(imsic_cfg.hart_index_bits, UL) < imsic_cfg.nr_parent_irqs)
            imsic_cfg.hart_index_bits++;
    }
    tmp = BITS_PER_LONG - IMSIC_MMIO_PAGE_SHIFT -
          imsic_cfg.guest_index_bits;
    if (tmp < imsic_cfg.hart_index_bits) {
        printk(XENLOG_ERR "%s: HART index bits too big\n", node->name);
        return -ENOENT;
    }

    /* Find number of group index bits */
    rc = dt_property_read_u32(node, "riscv,group-index-bits",
                  &imsic_cfg.group_index_bits);
    if (!rc)
        imsic_cfg.group_index_bits = 0;
    tmp = BITS_PER_LONG - IMSIC_MMIO_PAGE_SHIFT -
          imsic_cfg.guest_index_bits - imsic_cfg.hart_index_bits;
    if (tmp < imsic_cfg.group_index_bits) {
        printk(XENLOG_ERR "%s: group index bits too big\n", node->name);
        return -ENOENT;
    }

    /* Find first bit position of group index */
    tmp = IMSIC_MMIO_PAGE_SHIFT * 2;
    rc = dt_property_read_u32(node, "riscv,group-index-shift",
                  &imsic_cfg.group_index_shift);
    if (!rc)
        imsic_cfg.group_index_shift = tmp;
    if (imsic_cfg.group_index_shift < tmp) {
        printk(XENLOG_ERR "%s: group index shift too small\n", node->name);
        return -ENOENT;
    }
    tmp = imsic_cfg.group_index_bits + imsic_cfg.group_index_shift - 1;
    if (tmp >= BITS_PER_LONG) {
        printk(XENLOG_ERR "%s: group index shift too big\n", node->name);
        return -EINVAL;
    }

    /* Find number of interrupt identities */
    rc = dt_property_read_u32(node, "riscv,num-ids", &imsic_cfg.nr_ids);
    if (!rc) {
        printk(XENLOG_ERR "%s: number of interrupt identities not found\n",
            node->name);
        return -ENOENT;
    }
    if ((imsic_cfg.nr_ids < IMSIC_MIN_ID) ||
        (imsic_cfg.nr_ids >= IMSIC_MAX_ID) ||
        ((imsic_cfg.nr_ids & IMSIC_MIN_ID) != IMSIC_MIN_ID)) {
        printk(XENLOG_ERR "%s: invalid number of interrupt identities\n",
            node->name);
        return -EINVAL;
    }

    /* Compute base address */
    rc = dt_device_get_address(node, 0, &imsic_cfg.paddr_start, &size);
    if (rc || !imsic_cfg.paddr_start) {
        printk(XENLOG_ERR "%s: first MMIO resource not found\n", node->name);
        return -ENOENT;
    }
    imsic_cfg.size = size;
    imsic_cfg.paddr_start &= ~(BIT(imsic_cfg.guest_index_bits +
                   imsic_cfg.hart_index_bits + IMSIC_MMIO_PAGE_SHIFT, UL) - 1);
    imsic_cfg.paddr_start &= ~((BIT(imsic_cfg.group_index_bits, UL) - 1) <<
                   imsic_cfg.group_index_shift);
    imsic_cfg.paddr_end = imsic_cfg.paddr_start + imsic_cfg.size;
    imsic_cfg.vaddr_start = (vaddr_t) ioremap(imsic_cfg.paddr_start, imsic_cfg.size);
    if ( !imsic_cfg.vaddr_start ) {
        return -EFAULT;
    }
    imsic_cfg.vaddr_end = imsic_cfg.vaddr_start + imsic_cfg.size;
    return 0;
}
