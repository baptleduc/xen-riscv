/* SPDX-License-Identifier: MIT */
/*
 * xen/arch/riscv/imsic.c
 *
 * RISC-V Incoming MSI Controller support
 *
 * (c) 2024 Microchip Technology Inc.
 *
 */

#include <xen/bitmap.h>
#include <xen/bitops.h>
#include <xen/cpumask.h>
#include <xen/errno.h>
#include <xen/init.h>
#include <xen/iocap.h>
#include <xen/lib.h>
#include <xen/libfdt/libfdt.h>
#include <xen/percpu.h>
#include <xen/sched.h>
#include <xen/spinlock.h>
#include <xen/vmap.h>

#include <asm/imsic.h>
#include <asm/vaplic.h>

#define IMSIC_DISABLE_EIDELIVERY    0
#define IMSIC_ENABLE_EIDELIVERY     1
#define IMSIC_DISABLE_EITHRESHOLD   1
#define IMSIC_ENABLE_EITHRESHOLD    0

#define imsic_csr_write(c, v)   \
do {                            \
    csr_write(CSR_SISELECT, c); \
    csr_write(CSR_SIREG, v);    \
} while (0)

#define imsic_csr_read(c)       \
({                              \
    unsigned long v;            \
    csr_write(CSR_SISELECT, c); \
    v = csr_read(CSR_SIREG);    \
    v;                          \
})

#define imsic_csr_set(c, v)     \
do {                            \
    csr_write(CSR_SISELECT, c); \
    csr_set(CSR_SIREG, v);      \
} while (0)

#define imsic_csr_clear(c, v)   \
do {                            \
    csr_write(CSR_SISELECT, c); \
    csr_clear(CSR_SIREG, v);    \
} while (0)

#define imsic_vs_csr_swap(c, v)     \
({                                  \
    unsigned long r;                \
    csr_write(CSR_VSISELECT, c);    \
    r = csr_swap(CSR_VSIREG, v);    \
    r;                              \
})

#define imsic_vs_csr_read(c)        \
({                                  \
    unsigned long r;                \
    csr_write(CSR_VSISELECT, c);    \
    r = csr_read(CSR_VSIREG);       \
    r;                              \
})

#define imsic_swap_switchcase(ireq, v)      \
    case ireq:                              \
        return imsic_vs_csr_swap(ireq, v);
#define imsic_swap_switchcase_2(ireq, v)    \
    imsic_swap_switchcase(ireq + 0, v)      \
    imsic_swap_switchcase(ireq + 1, v)
#define imsic_swap_switchcase_4(ireq, v)    \
    imsic_swap_switchcase_2(ireq + 0, v)    \
    imsic_swap_switchcase_2(ireq + 2, v)
#define imsic_swap_switchcase_8(ireq, v)    \
    imsic_swap_switchcase_4(ireq + 0, v)    \
    imsic_swap_switchcase_4(ireq + 4, v)
#define imsic_swap_switchcase_16(ireq, v)   \
    imsic_swap_switchcase_8(ireq + 0, v)    \
    imsic_swap_switchcase_8(ireq + 8, v)
#define imsic_swap_switchcase_32(ireq, v)   \
    imsic_swap_switchcase_16(ireq + 0, v)   \
    imsic_swap_switchcase_16(ireq + 16, v)
#define imsic_swap_switchcase_64(ireq, v)   \
    imsic_swap_switchcase_32(ireq + 0, v)   \
    imsic_swap_switchcase_32(ireq + 32, v)

#define imsic_vs_csr_write(c, v)    \
do {                                \
    csr_write(CSR_VSISELECT, c);    \
    csr_write(CSR_VSIREG, v);       \
} while ( 0 )

#define imsic_write_switchcase(ireg, v) \
    case ireg:                          \
        imsic_vs_csr_write(ireg, v);    \
        break;
#define imsic_write_switchcase_2(ireg, v)   \
    imsic_write_switchcase(ireg + 0, v)	    \
    imsic_write_switchcase(ireg + 1, v)
#define imsic_write_switchcase_4(ireg, v)   \
    imsic_write_switchcase_2(ireg + 0, v)   \
    imsic_write_switchcase_2(ireg + 2, v)
#define imsic_write_switchcase_8(ireg, v)   \
    imsic_write_switchcase_4(ireg + 0, v)   \
    imsic_write_switchcase_4(ireg + 4, v)
#define imsic_write_switchcase_16(ireg, v)  \
    imsic_write_switchcase_8(ireg + 0, v)   \
    imsic_write_switchcase_8(ireg + 8, v)
#define imsic_write_switchcase_32(ireg, v)  \
    imsic_write_switchcase_16(ireg + 0, v)  \
    imsic_write_switchcase_16(ireg + 16, v)
#define imsic_write_switchcase_64(ireg, v)  \
    imsic_write_switchcase_32(ireg + 0, v)  \
    imsic_write_switchcase_32(ireg + 32, v)

static unsigned long imsic_eix_swap(int ireg, unsigned long val)
{
    switch ( ireg ) {
    imsic_swap_switchcase_64(IMSIC_EIP0, val)
    imsic_swap_switchcase_64(IMSIC_EIE0, val)
    }

    return 0;
}

static void imsic_eix_write(int ireg, unsigned long val)
{
    switch ( ireg ) {
    imsic_write_switchcase_64(IMSIC_EIP0, val)
    imsic_write_switchcase_64(IMSIC_EIE0, val)
    }
}

#define imsic_vs_csr_set(c, v)  \
do {                            \
    csr_write(CSR_VSISELECT, c);\
    csr_set(CSR_VSIREG, v);     \
} while ( 0 )

#define imsic_set_switchcase(ireg, v)   \
    case ireg:                          \
        imsic_vs_csr_set(ireg, v);      \
        break;
#define imsic_set_switchcase_2(ireg, v) \
    imsic_set_switchcase(ireg + 0, v)   \
    imsic_set_switchcase(ireg + 1, v)
#define imsic_set_switchcase_4(ireg, v) \
    imsic_set_switchcase_2(ireg + 0, v) \
    imsic_set_switchcase_2(ireg + 2, v)
#define imsic_set_switchcase_8(ireg, v) \
    imsic_set_switchcase_4(ireg + 0, v) \
    imsic_set_switchcase_4(ireg + 4, v)
#define imsic_set_switchcase_16(ireg, v) \
    imsic_set_switchcase_8(ireg + 0, v)  \
    imsic_set_switchcase_8(ireg + 8, v)
#define imsic_set_switchcase_32(ireg, v) \
    imsic_set_switchcase_16(ireg + 0, v) \
    imsic_set_switchcase_16(ireg + 16, v)
#define imsic_set_switchcase_64(ireg, v) \
    imsic_set_switchcase_32(ireg + 0, v) \
    imsic_set_switchcase_32(ireg + 32, v)

static void imsic_eix_set(int ireg, unsigned long val)
{
    switch (ireg) {
    imsic_set_switchcase_64(IMSIC_EIP0, val)
    imsic_set_switchcase_64(IMSIC_EIE0, val)
    }
}

extern int riscv_of_processor_hartid(struct dt_device_node *node, unsigned long *hart);

struct imsic_config imsic_cfg;
static spinlock_t pool_lock;
static int domain_id_pool[IMSIC_GEILEN] = {[0 ... IMSIC_GEILEN-1] = -1};

struct imsic_hgei_bmp {
    unsigned long bmp;
    spinlock_t lock;
};

/*
 * bitmap for each physical cpus to detect which VS ( guest )
 * interrupt file ( IF ) id was used.
 */
static DEFINE_PER_CPU(struct imsic_hgei_bmp, imsic_hgei);

unsigned short imsic_alloc_hgei(struct vcpu *v)
{
    unsigned long hartid = cpu_physical_id(v->processor);
    unsigned long vs_file_id;

    struct imsic_hgei_bmp *hgei_bmp = &per_cpu(imsic_hgei, hartid);
    unsigned long *hart_vsfile_bmp = &hgei_bmp->bmp;
    unsigned long flags;

    /*
     * All vCPU guest interrupt files are used and we don't support a case
     * when number of vCPU on 1 pCPU is bigger then IMSIC_GEILEN
     */
    ASSERT( *hart_vsfile_bmp != -1UL);

    spin_lock_irqsave(&hgei_bmp->lock, flags);
    vs_file_id = find_first_zero_bit(hart_vsfile_bmp, sizeof(*hart_vsfile_bmp));
    set_bit(vs_file_id, hart_vsfile_bmp);
    spin_unlock_irqrestore(&hgei_bmp->lock, flags);

#ifdef IMSIC_DEBUG
    printk("%s: d%dv%d: hartid[%ld, xen_%ld]_bmp=0x%lx\n",
           __func__,  v->domain->domain_id, v->vcpu_id,
           cpu_physical_id(v->processor),
           hartid, *hart_vsfile_bmp);
#endif

    /*
     * The vs_file_id shouldn't be zero, as it will indicate that no guest
     * external interrupt source is selected for VS-level external interrupts
     * according to RISC-V priviliged spec:
     *   8.2.1 Hypervisor Status Register (hstatus) in RISC-V priviliged spec:
     *
     *   The VGEIN (Virtual Guest External Interrupt Number) field selects
     *   a guest external interrupt source for VS-level external interrupts.
     *   VGEIN is a WLRL field that must be able to hold values between zero
     *   and the maximum guest external interrupt number (known as GEILEN),
     *   inclusive.
     *   When VGEIN=0, no guest external interrupt source is selected for
     *   VS-level external interrupts.
     */
    return vs_file_id + 1;
}

void imsic_free_hgei(int pcpu, int hgei)
{
    unsigned long flags;

    struct imsic_hgei_bmp *hgei_bmp = &per_cpu(imsic_hgei, pcpu);

    spin_lock_irqsave(&hgei_bmp->lock, flags);
    clear_bit(hgei - 1, &hgei_bmp->bmp);
    spin_unlock_irqrestore(&hgei_bmp->lock, flags);

#ifdef IMSIC_DEBUG
    printk("%s: hartid[%d, hgei(%d)]_bmp=0x%lx\n",
           __func__, pcpu, hgei, hgei_bmp->bmp);
#endif
}

static int __init imsic_get_parent_hartid(struct dt_device_node *node,
                      uint32_t index, unsigned long *hartid)
{
    int res;
    unsigned long hart;
    struct dt_phandle_args args;

    /* Try the new-style interrupts-extended first */
    res = dt_parse_phandle_with_args(node, "interrupts-extended",
                                     "#interrupt-cells", index, &args);
    if ( !res )
    {
        res = riscv_of_processor_hartid(args.np->parent, &hart);
        if ( res < 0 ) {
            return -EINVAL;
        }
        *hartid = hart;
    }
    return res;
}

int imsic_register_domain(const struct domain *d)
{
    spin_lock(&pool_lock);

    for( int i = 0; i < IMSIC_GEILEN; i++)
    {
        if ( domain_id_pool[i] == -1 )
        {
            domain_id_pool[i] = d->domain_id;
            spin_unlock(&pool_lock);
            return 0;
        } 
    }

    spin_unlock(&pool_lock);

    return -ENODEV;
}

int imsic_get_guest_interrupt_file(const struct domain *d)
{
    spin_lock(&pool_lock);

    for( int i = 0; i < IMSIC_GEILEN; i++ )
    {
        if ( domain_id_pool[i] == d->domain_id )
        {
            spin_unlock(&pool_lock);
            return i + 1;
        }
    }

    spin_unlock(&pool_lock);

    return -ENODEV;
}

int imsic_unregister_domain(const struct domain *d)
{
    spin_lock(&pool_lock);

    for ( int i = 0; i < IMSIC_GEILEN; i++ )
    {
        if ( domain_id_pool[i] == d->domain_id )
        {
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

int imsic_permit_access(struct domain *d)
{
    unsigned long imsic_region_size =
            BIT(imsic_cfg.guest_index_bits, UL) * IMSIC_MMIO_PAGE_SZ * NR_CPUS;
    paddr_t s = imsic_cfg.base_addr;
    unsigned long e = PAGE_ALIGN(s + imsic_region_size - 1);
    int res;

    res = iomem_permit_access(d, paddr_to_pfn(s), paddr_to_pfn(e));
    if ( res )
    {
        printk(XENLOG_ERR "Unable to permit to dom%d access to"
            " 0x%"PRIpaddr" - 0x%"PRIpaddr"\n",
            d->domain_id, s & PAGE_MASK, PAGE_ALIGN(s + IMSIC_MMIO_PAGE_SZ - 1));

        return res;
    }

    return res;
}

int imsic_iomem_deny_access(struct domain *d)
{
    int res;
    uint32_t cpu;
    uint64_t guest_offset = imsic_get_guest_interrupt_file(d) * IMSIC_MMIO_PAGE_SZ;          

    for ( cpu = 0; cpu < d->max_vcpus; cpu++ )
    {
        uint64_t hart_id = cpu_physical_id(d->vcpu[cpu]->processor);
        paddr_t paddr = imsic_cfg.msi[hart_id].base_addr + 
            imsic_cfg.msi[hart_id].offset + guest_offset;
        vaddr_t vaddr = imsic_cfg.base_addr + (IMSIC_MMIO_PAGE_SZ * cpu) ;

        res = iomem_permit_access(d, paddr_to_pfn(paddr),
                                  paddr_to_pfn(PAGE_ALIGN(paddr + IMSIC_MMIO_PAGE_SZ - 1)));
        if ( res )
        {
            printk(XENLOG_ERR "Unable to permit to dom%d access to"
                " 0x%"PRIpaddr" - 0x%"PRIpaddr"\n",
                d->domain_id, paddr & PAGE_MASK, PAGE_ALIGN(paddr + IMSIC_MMIO_PAGE_SZ - 1));
            return res;
        }

        res = guest_physmap_add_entry(d,
            gaddr_to_gfn(vaddr),
            maddr_to_mfn(paddr),
            get_order_from_bytes(IMSIC_MMIO_PAGE_SZ),
            p2m_ram_rw /* p2m_mmio_direct_c */);
        if ( res < 0 )
        {
            printk(XENLOG_ERR
                   "Failed to map %"PRIpaddr" to the guest at%"PRIpaddr"\n",
                   paddr, vaddr);
            return -EFAULT;
        }
    }

    return 0;
}

static int imsic_make_reg_property(
                    struct domain *d, 
                    void *fdt, 
                    const struct dt_device_node *imsic_node)
{
    __be32 regs[4];

    regs[0] = __cpu_to_be32(imsic_cfg.base_addr >> 32);
    regs[1] = __cpu_to_be32(imsic_cfg.base_addr);
    regs[2] = __cpu_to_be32((IMSIC_MMIO_PAGE_SZ * d->max_vcpus) >> 32);
    regs[3] = __cpu_to_be32(IMSIC_MMIO_PAGE_SZ * d->max_vcpus);

    return fdt_property(fdt, "reg", regs, sizeof(regs));
}

static int imsic_set_interrupt_extended_prop(struct domain *d, void *fdt)
{
    uint32_t len = 0, pos = 0, cpu, phandle, irq_ext[NR_CPUS*2];
    char buf[64];

    for ( cpu = 0; cpu < d->max_vcpus; cpu++ )
    {
        snprintf(buf, sizeof(buf), "/cpus/cpu@%u/interrupt-controller", cpu);
        phandle = fdt_get_phandle(fdt, fdt_path_offset(fdt, buf));
        if (phandle  <= 0)
            return phandle;

        irq_ext[pos++] = cpu_to_be32(phandle);
        len += sizeof(uint32_t);
        irq_ext[pos++] = cpu_to_be32(IRQ_S_EXT);
        len += sizeof(uint32_t);
    }

    return fdt_property(fdt, "interrupts-extended", (void*)irq_ext, len);  
}

int imsic_make_dt_node(struct domain *d, void *fdt, const struct dt_device_node *imsic_node)
{
    uint32_t len;
    const void *data = NULL;
    int res = 0;

    res = fdt_begin_node(fdt, imsic_node->full_name);
    if ( res )
        return res;

    data = dt_get_property(imsic_node, "compatible", &len);
    if ( !data )
    {
        printk(XENLOG_ERR "%s: Can't find 'compatible' property\n", imsic_node->full_name);
        return -ENOENT;
    }

    res = fdt_property(fdt, "compatible", data, len);
    if ( res )
        return res;

    res = imsic_make_reg_property(d, fdt, imsic_node);
    if ( res )
        return res;

    res = imsic_set_interrupt_extended_prop(d, fdt);
    if ( res )
        return res;

    data = dt_get_property(imsic_node, "riscv,num-ids", &len);
    if ( !data )
    {
        printk(XENLOG_ERR "%s: Can't find 'riscv,num-ids' property\n", imsic_node->full_name);
        return -ENOENT;
    }

    res = fdt_property(fdt, "riscv,num-ids", data, len);
    if ( res )
        return res;

    data = dt_get_property(imsic_node, "riscv,hart-index-bits", &len);
    if ( data )
    {
        res = fdt_property(fdt, "riscv,hart-index-bits", data, len);
        if ( res )
            return res;
    }

    res = fdt_property(fdt, "msi-controller", NULL, 0);
    if ( res )
        return res;

    res = fdt_property_u32(fdt, "#msi-cells", 0);
    if ( res )
        return res;

    res = fdt_property(fdt, "interrupt-controller", NULL, 0);
    if ( res )
        return res;

    data = dt_get_property(imsic_node, "#interrupt-cells", &len);
    if ( !data )
    {
        printk(XENLOG_ERR "%s: Can't find '#interrupt-cells' property\n", imsic_node->full_name);
        return -ENOENT;
    }

    res = fdt_property(fdt, "#interrupt-cells", data, len);
    if ( res )
        return res;

    res = fdt_generate_phandle(fdt, &imsic_cfg.phandle);
    if ( res )
        return res;

    res = fdt_property_cell(fdt, "phandle", imsic_cfg.phandle);
    if ( res )
            return res;

    return fdt_end_node(fdt);
}

int imsic_parse_node(struct dt_device_node *node,
                     uint32_t *nr_parent_irqs)
{
    int rc; 
    uint32_t tmp;
    paddr_t base_addr;

    /* Find number of parent interrupts */
    *nr_parent_irqs = dt_number_of_irq(node);
    if ( !*nr_parent_irqs )
    {
        printk(XENLOG_ERR "%s: no parent irqs available\n", node->name);
        return -ENOENT;
    }

    /* Find number of guest index bits in MSI address */
    rc = dt_property_read_u32(node, "riscv,guest-index-bits",
                  &imsic_cfg.guest_index_bits);
    if ( !rc )
        imsic_cfg.guest_index_bits = 0;
    tmp = BITS_PER_LONG - IMSIC_MMIO_PAGE_SHIFT;
    if ( tmp < imsic_cfg.guest_index_bits )
    {
        printk(XENLOG_ERR "%s: guest index bits too big\n", node->name);
        return -ENOENT;
    }

    /* Find number of HART index bits */
    rc = dt_property_read_u32(node, "riscv,hart-index-bits",
                  &imsic_cfg.hart_index_bits);
    if ( !rc )
    {
        /* Assume default value */
        imsic_cfg.hart_index_bits = fls(*nr_parent_irqs);
        if ( BIT(imsic_cfg.hart_index_bits, UL) < *nr_parent_irqs )
            imsic_cfg.hart_index_bits++;
    }
    tmp = BITS_PER_LONG - IMSIC_MMIO_PAGE_SHIFT -
          imsic_cfg.guest_index_bits;
    if ( tmp < imsic_cfg.hart_index_bits )
    {
        printk(XENLOG_ERR "%s: HART index bits too big\n", node->name);
        return -ENOENT;
    }

    /* Find number of group index bits */
    rc = dt_property_read_u32(node, "riscv,group-index-bits",
                  &imsic_cfg.group_index_bits);
    if ( !rc )
        imsic_cfg.group_index_bits = 0;
    tmp = BITS_PER_LONG - IMSIC_MMIO_PAGE_SHIFT -
          imsic_cfg.guest_index_bits - imsic_cfg.hart_index_bits;
    if ( tmp < imsic_cfg.group_index_bits )
    {
        printk(XENLOG_ERR "%s: group index bits too big\n", node->name);
        return -ENOENT;
    }

    /* Find first bit position of group index */
    tmp = IMSIC_MMIO_PAGE_SHIFT * 2;
    rc = dt_property_read_u32(node, "riscv,group-index-shift",
                  &imsic_cfg.group_index_shift);
    if ( !rc )
        imsic_cfg.group_index_shift = tmp;

    if ( imsic_cfg.group_index_shift < tmp )
    {
        printk(XENLOG_ERR "%s: group index shift too small\n", node->name);
        return -ENOENT;
    }

    tmp = imsic_cfg.group_index_bits + imsic_cfg.group_index_shift - 1;
    if ( tmp >= BITS_PER_LONG )
    {
        printk(XENLOG_ERR "%s: group index shift too big\n", node->name);
        return -EINVAL;
    }

    /* Find number of interrupt identities */
    rc = dt_property_read_u32(node, "riscv,num-ids", &imsic_cfg.nr_ids);
    if ( !rc )
    {
        printk(XENLOG_ERR "%s: number of interrupt identities not found\n",
            node->name);
        return -ENOENT;
    }

    if ( (imsic_cfg.nr_ids < IMSIC_MIN_ID) ||
         (imsic_cfg.nr_ids >= IMSIC_MAX_ID) ||
         ((imsic_cfg.nr_ids & IMSIC_MIN_ID) != IMSIC_MIN_ID) )
    {
        printk(XENLOG_ERR "%s: invalid number of interrupt identities\n",
            node->name);
        return -EINVAL;
    }

    /* Compute base address */
    imsic_cfg.nr_mmios = 0;
    rc = dt_device_get_address(node, imsic_cfg.nr_mmios, &base_addr, NULL);
    if (rc)
    {
        printk(XENLOG_ERR "%s: first MMIO resource not found\n", node->name);
        return -EINVAL;
    }

    imsic_cfg.base_addr = base_addr;
    imsic_cfg.base_addr &= ~(BIT(imsic_cfg.guest_index_bits +
                   imsic_cfg.hart_index_bits +
                   IMSIC_MMIO_PAGE_SHIFT, UL) - 1);
    imsic_cfg.base_addr &= ~((BIT(imsic_cfg.group_index_bits, UL) - 1) <<
                   imsic_cfg.group_index_shift);

    /* Find number of MMIO register sets */
    imsic_cfg.nr_mmios++;
    while ( !dt_device_get_address(node, imsic_cfg.nr_mmios, &base_addr, NULL) )
        imsic_cfg.nr_mmios++;
    return 0;
}

// __attribute__((optimize("O0")))
static void imsic_vsfile_local_read(void *data)
{
    unsigned int i;
    struct imsic_mrif_eix *eix;
    struct imsic_vsfile_read_data *idata = data;
    struct imsic_mrif *mrif = idata->mrif;
    unsigned long new_hstatus, old_hstatus, old_vsiselect;

    old_vsiselect = csr_read(CSR_VSISELECT);
    old_hstatus = csr_read(CSR_HSTATUS);
    new_hstatus = old_hstatus & ~HSTATUS_VGEIN;
    new_hstatus |= ((unsigned long)idata->hgei) << HSTATUS_VGEIN_SHIFT;
    csr_write(CSR_HSTATUS, new_hstatus);

    /*
     * We don't use imsic_mrif_atomic_xyz() functions to store
     * values in MRIF because imsic_vsfile_read() is always called
     * with pointer to temporary MRIF on stack.
     */

    mrif->eidelivery = imsic_vs_csr_swap(IMSIC_EIDELIVERY, 0);
    mrif->eithreshold = imsic_vs_csr_swap(IMSIC_EITHRESHOLD, 0);
    for ( i = 0; i < idata->nr_eix; i++ )
    {
        eix = &mrif->eix[i];
        eix->eip[0] = imsic_eix_swap(IMSIC_EIP0 + i * 2, 0);
        eix->eie[0] = imsic_eix_swap(IMSIC_EIE0 + i * 2, 0);
#ifdef CONFIG_RISCV_32
        eix->eip[1] = imsic_eix_swap(IMSIC_EIP0 + i * 2 + 1, 0);
        eix->eie[1] = imsic_eix_swap(IMSIC_EIE0 + i * 2 + 1, 0);
#endif

        // if (( eix->eie[0] ) || ( eix->eip[0] ))
        //     printk("%s: eie(%lx) eip(%lx)\n",__func__, eix->eie[0], eix->eip[0]);
    }

    csr_write(CSR_HSTATUS, old_hstatus);
    csr_write(CSR_VSISELECT, old_vsiselect);
}

static void imsic_vsfile_read(int vsfile_hgei, int vsfile_cpu,
                              unsigned int nr_eix, bool clear,
                              struct imsic_mrif *mrif)
{
    struct imsic_vsfile_read_data idata;

    /* We can only read clear if we have a IMSIC VS-file */
    if ( vsfile_cpu < 0 || vsfile_hgei <= 0 )
        return;

    /* We can only read clear on local CPU */
    idata.hgei = vsfile_hgei;
    idata.nr_eix = nr_eix;
    idata.clear = clear;
    idata.mrif = mrif;
    imsic_vsfile_local_read(&idata);
}

// __attribute__((optimize("O0")))
void imsic_state_save(struct vcpu *v)
{
    unsigned long curr_pcpu = cpu_physical_id(v->processor);
    struct vaplic *vaplic = to_vaplic(v->domain->arch.vgic);
    struct aplic_priv *aplic_priv = vaplic->base.info->private;
    struct imsic_mrif *tmrif = &aplic_priv->imsic_mrif;

#ifdef IMSIC_DEBUG
    printk("%s: d%dv%d: curr_pcpu(%ld) vsfile_hgei(0x%lx) vsfile_pcpu(0x%x)\n",
           __func__,  v->domain->domain_id, v->vcpu_id, curr_pcpu,
           v->arch.vsfile_hgei, v->arch.vsfile_pcpu);
#endif

    imsic_vsfile_read(v->arch.vsfile_hgei, v->arch.vsfile_pcpu,
                      imsic_cfg.nr_hw_eix, true, tmrif);

    /* save current pCPU for vCPU */
    v->arch.vsfile_pcpu = curr_pcpu;
}

static void imsic_vsfile_local_clear(int vsfile_hgei, unsigned int nr_eix)
{
    unsigned  int i;
    unsigned long new_hstatus, old_hstatus, old_vsiselect;

    /* We can only zero-out if we have a IMSIC VS-file */
    if (vsfile_hgei <= 0)
        return;

    old_vsiselect = csr_read(CSR_VSISELECT);
    old_hstatus = csr_read(CSR_HSTATUS);
    new_hstatus = old_hstatus & ~HSTATUS_VGEIN;
    new_hstatus |= ((unsigned long)vsfile_hgei) << HSTATUS_VGEIN_SHIFT;
    csr_write(CSR_HSTATUS, new_hstatus);

    imsic_vs_csr_write(IMSIC_EIDELIVERY, 0);
    imsic_vs_csr_write(IMSIC_EITHRESHOLD, 0);
    for (i = 0; i < nr_eix; i++) {
        imsic_eix_write(IMSIC_EIP0 + i * 2, 0);
        imsic_eix_write(IMSIC_EIE0 + i * 2, 0);
#ifdef CONFIG_RISCV_32
        imsic_eix_write(IMSIC_EIP0 + i * 2 + 1, 0);
        imsic_eix_write(IMSIC_EIE0 + i * 2 + 1, 0);
#endif
    }

    csr_write(CSR_HSTATUS, old_hstatus);
    csr_write(CSR_VSISELECT, old_vsiselect);
}

static void imsic_vsfile_local_update(int vsfile_hgei, uint32_t nr_eix,
                      struct imsic_mrif *mrif)
{
    unsigned int i;
    struct imsic_mrif_eix *eix;
    unsigned long new_hstatus, old_hstatus, old_vsiselect;

    /* We can only update if we have a HW IMSIC context */
    if (vsfile_hgei <= 0)
        return;

    /*
     * We don't use imsic_mrif_atomic_xyz() functions to read values
     * from MRIF in this function because it is always called with
     * pointer to temporary MRIF on stack.
     */

    old_vsiselect = csr_read(CSR_VSISELECT);
    old_hstatus = csr_read(CSR_HSTATUS);
    new_hstatus = old_hstatus & ~HSTATUS_VGEIN;
    new_hstatus |= ((unsigned long)vsfile_hgei) << HSTATUS_VGEIN_SHIFT;
    csr_write(CSR_HSTATUS, new_hstatus);

    for ( i = 0; i < nr_eix; i++ )
    {
        eix = &mrif->eix[i];

        // if ( ( eix->eip[0] ) || ( eix->eip[0] ) )
        //     BUG();

        imsic_eix_set(IMSIC_EIP0 + i * 2, eix->eip[0]);
        imsic_eix_set(IMSIC_EIE0 + i * 2, eix->eie[0]);
#ifdef CONFIG_RISCV_32
        imsic_eix_set(IMSIC_EIP0 + i * 2 + 1, eix->eip[1]);
        imsic_eix_set(IMSIC_EIE0 + i * 2 + 1, eix->eie[1]);
#endif
    }
    imsic_vs_csr_write(IMSIC_EITHRESHOLD, mrif->eithreshold);
    imsic_vs_csr_write(IMSIC_EIDELIVERY, mrif->eidelivery);

    csr_write(CSR_HSTATUS, old_hstatus);
    csr_write(CSR_VSISELECT, old_vsiselect);
}

// #define IMSIC_DEBUG


// /** Invalidate all possible Stage2 TLBs */
void __hfence_gvma_all(void);

// /** Invalidate all possible Stage2 TLBs */
void __hfence_vvma_all(void);

// __attribute__((optimize("O0")))
void imsic_state_restore(struct vcpu *v)
{
    unsigned long curr_pcpu = cpu_physical_id(v->processor);
    unsigned long old_vsfile_pcpu;
    unsigned int old_vsfile_hgei;
    unsigned long flags;
    unsigned int new_vsfile_hgei = -1U;
    struct domain *d = v->domain;
    vaddr_t gaddr = imsic_cfg.base_addr + (IMSIC_MMIO_PAGE_SZ * v->vcpu_id);
    paddr_t paddr;
    int res;
    struct imsic_mrif tmrif;
    struct vaplic *vaplic = to_vaplic(v->domain->arch.vgic);
    struct aplic_priv *aplic_priv = vaplic->base.info->private;
    struct imsic_mrif *tmrif_ = &aplic_priv->imsic_mrif;

#ifdef IMSIC_DEBUG
    printk("%ld\n", tmrif_->eidelivery);
#endif

    read_lock_irqsave(&v->arch.vsfile_lock, flags);
    old_vsfile_pcpu = v->arch.vsfile_pcpu;
    old_vsfile_hgei = v->arch.vsfile_hgei;
    read_unlock_irqrestore(&v->arch.vsfile_lock, flags);


#ifdef IMSIC_DEBUG
    printk("%s: d%dv%d: curr_pcpu(%ld) vsfile_hgei(0x%lx) vsfile_pcpu(0x%x)\n",
           __func__,  v->domain->domain_id, v->vcpu_id, curr_pcpu,
           v->arch.vsfile_hgei, v->arch.vsfile_pcpu);
#endif

    if ( ( v->arch.is_imsic_initialized ) && ( old_vsfile_pcpu == curr_pcpu ) )
    {
        // printk("%s: vcpu(%d) IMSIC_EIE0(%lx)\n", __func__, v->vcpu_id, imsic_vs_csr_read(IMSIC_EIE0));
        // BUG_ON(old_vsfile_hgei != ( (v->arch.hstatus & HSTATUS_VGEIN) >> HSTATUS_VGEIN_SHIFT ));


        imsic_vsfile_local_update(old_vsfile_hgei, imsic_cfg.nr_hw_eix, tmrif_);
        // vaplic_update_target2(old_vsfile_hgei);

        // printk("vcpu(%d) vgein(%ld)\n", v->vcpu_id, v->arch.hstatus & HSTATUS_VGEIN);
        return;
    }

    /* Allocate new IMSIC VS-file */
    new_vsfile_hgei = imsic_alloc_hgei(v);
#ifdef IMSIC_DEBUG
    printk("%s: d%dv%d: new_vsfile_hgei=0x%x\n",
            __func__,  v->domain->domain_id, v->vcpu_id,
            new_vsfile_hgei);
#endif

    /*
     * At this point, all interrupt producers are still using
     * to the old IMSIC VS-file so we first move all interrupt
     * producers to the new IMSIC VS-file.
     */

    /* Zero-out new IMSIC VS-file */
    imsic_vsfile_local_clear(new_vsfile_hgei, imsic_cfg.nr_hw_eix);

    /* Update G-stage mapping for the new IMSIC VS-file */

    if ( v->arch.is_imsic_initialized )
    {
        paddr = imsic_cfg.msi[old_vsfile_pcpu].base_addr + ( old_vsfile_pcpu * 8 * IMSIC_MMIO_PAGE_SZ ) + ( (old_vsfile_hgei) * IMSIC_MMIO_PAGE_SZ );

    #ifdef IMSIC_DEBUG
        printk("%s: d%dv%d: umapping: paddr(0x%lx) -> guest_addr(0x%lx) -> %lx\n",
            __func__, v->domain->domain_id, v->vcpu_id,
            paddr, gaddr, old_vsfile_pcpu);
    #endif

        res = guest_physmap_remove_page(d, gaddr_to_gfn(gaddr), maddr_to_mfn(paddr),
                                        get_order_from_bytes(IMSIC_MMIO_PAGE_SZ));
        if ( res < 0 )
        {
            printk(XENLOG_ERR
                "%s: Failed to unmap %"PRIpaddr" to the guest at %"PRIpaddr"\n",
                __func__, paddr, gaddr);

            BUG();
        }
        // __hfence_gvma_all();
        // __hfence_vvma_all();
    }

    paddr = imsic_cfg.msi[curr_pcpu].base_addr + ( curr_pcpu * 8 * IMSIC_MMIO_PAGE_SZ ) + ( (new_vsfile_hgei) * IMSIC_MMIO_PAGE_SZ );

#ifdef IMSIC_DEBUG
    printk("%s: d%dv%d: mapping: paddr(0x%lx) -> guest_addr(0x%lx) -> pcpu(%lx)\n",
           __func__, v->domain->domain_id, v->vcpu_id,
           paddr, gaddr, curr_pcpu);
#endif

    res = guest_physmap_add_entry(d, gaddr_to_gfn(gaddr), maddr_to_mfn(paddr),
                                  get_order_from_bytes(IMSIC_MMIO_PAGE_SZ),
                                  p2m_ram_rw /* p2m_mmio_direct_c */);
    if ( res < 0 )
    {
        printk(XENLOG_ERR
            "%s: Failed to map %"PRIpaddr" to the guest at %"PRIpaddr"\n",
            __func__, paddr, gaddr);

        BUG_ON("imsic mapping failed");
    }

        // __hfence_gvma_all();
        // __hfence_vvma_all();

    write_lock_irqsave(&v->arch.vsfile_lock, flags);
    v->arch.vsfile_hgei = new_vsfile_hgei;
    v->arch.vsfile_pcpu = curr_pcpu;
    write_unlock_irqrestore(&v->arch.vsfile_lock, flags);

    /*
     * At this point, all interrupt producers have been moved
     * to the new IMSIC VS-file so we move register state from
     * the old IMSIC VS/SW-file to the new IMSIC VS-file.
     */

    memset(&tmrif, 0, sizeof(tmrif));
    if ( old_vsfile_pcpu >= 0 ) {
          /* Read and clear register state from old IMSIC VS-file */
        imsic_vsfile_read(old_vsfile_hgei, old_vsfile_pcpu,
                          imsic_cfg.nr_hw_eix, true, &tmrif);

        /* Free-up old IMSIC VS-file */
        imsic_free_hgei(old_vsfile_pcpu, old_vsfile_hgei);
    } else {
        BUG_ON("IMSIC SW-file isn't supported");
    }

    /* Restore register state in the new IMSIC VS-file */
    imsic_vsfile_local_update(new_vsfile_hgei, imsic_cfg.nr_hw_eix, &tmrif);

    /* Set VCPU HSTATUS.VGEIN to new IMSIC VS-file */
    v->arch.hstatus &= ~HSTATUS_VGEIN;
    if ( new_vsfile_hgei > 0 )
        v->arch.hstatus |=
            ((unsigned long)new_vsfile_hgei) << HSTATUS_VGEIN_SHIFT;

    v->arch.is_imsic_initialized = 1;
}

int __init imsic_init(struct dt_device_node *node)
{
    int rc;
    unsigned long reloff, hartid;
    uint32_t nr_parent_irqs, index, nr_handlers = 0;
    paddr_t base_addr;

    spin_lock_init(&pool_lock);
   
    /* Parse IMSIC node */
    rc = imsic_parse_node(node, &nr_parent_irqs);
    if ( rc )
        return rc;

    /* Allocate MMIO resource array */
    imsic_cfg.mmios = xzalloc_array(struct imsic_mmios, imsic_cfg.nr_mmios);
    if ( !imsic_cfg.mmios )
        return -ENOMEM;

    /* check MMIO register sets */
    for ( int i = 0; i < imsic_cfg.nr_mmios; i++ )
    {
        rc = dt_device_get_address(node, i, &imsic_cfg.mmios[i].base_addr, &imsic_cfg.mmios[i].size);
        if ( rc )
        {
            printk(XENLOG_ERR "%s:  unable to parse MMIO regset %d\n", 
                node->name, i);
            goto imsic_init_err;
        }

        base_addr = imsic_cfg.mmios[i].base_addr;
        base_addr &= ~(BIT(imsic_cfg.guest_index_bits +
                   imsic_cfg.hart_index_bits +
                   IMSIC_MMIO_PAGE_SHIFT, UL) - 1);
        base_addr &= ~((BIT(imsic_cfg.group_index_bits, UL) - 1) <<
                   imsic_cfg.group_index_shift);
        if (base_addr != imsic_cfg.base_addr)
        {
            rc = -EINVAL;
            printk(XENLOG_ERR "%s: address mismatch for regset %d\n", 
                node->name, i);
            goto imsic_init_err;
        }
    }

    /* Configure handlers for target CPUs */
    for ( int i = 0; i < nr_parent_irqs; i++)
    {
        rc = imsic_get_parent_hartid(node, i, &hartid);
        if ( rc )
        {
            printk(XENLOG_WARNING "%s: hart ID for parent irq%d not found\n",
                node->name, i);
            continue;
        }

        if ( hartid > NR_CPUS )
        {
            printk(XENLOG_WARNING "%s: unsupported hart ID=%lu for parent irq%d\n",
                node->name, hartid, i);
            continue;
        }

        /* Find MMIO location of MSI page */
        index = imsic_cfg.nr_mmios;
        reloff = i * BIT(imsic_cfg.guest_index_bits, UL) * IMSIC_MMIO_PAGE_SZ;
        for (int j = 0; imsic_cfg.nr_mmios; j++)
        {
            if ( reloff < imsic_cfg.mmios[j].size )
            {
                index = j;
                break;
            }

            /*
             * MMIO region size may not be aligned to
             * BIT(global->guest_index_bits) * IMSIC_MMIO_PAGE_SZ
             * if holes are present.
             */
            reloff -= ROUNDUP(imsic_cfg.mmios[j].size,
                BIT(imsic_cfg.guest_index_bits, UL) * IMSIC_MMIO_PAGE_SZ);
        }

        if ( index >= imsic_cfg.nr_mmios )
        {
            printk(XENLOG_WARNING "%s: MMIO not found for parent irq%d\n",
                node->name, i);
            continue;
        }

        if ( !IS_ALIGNED(imsic_cfg.msi[hartid].base_addr + reloff, PAGE_SIZE) )
        {
            printk(XENLOG_WARNING "%s: MMIO address 0x%lx is not aligned on a page\n",
                node->name, imsic_cfg.msi[hartid].base_addr + reloff);
            imsic_cfg.msi[hartid].offset = 0;
            imsic_cfg.msi[hartid].base_addr = 0;
            continue;
        }

        imsic_cfg.mmios[index].harts[hartid] = true;
        imsic_cfg.msi[hartid].base_addr = imsic_cfg.mmios[index].base_addr;
        imsic_cfg.msi[hartid].offset = reloff;
        nr_handlers++;
    }

    if ( !nr_handlers )
    {
        printk(XENLOG_ERR "%s: No CPU handlers found\n", node->name);
        rc = -ENODEV;
        goto imsic_init_err;
    }

    imsic_cfg.nr_hw_eix = BITS_TO_UINT_64(imsic_cfg.nr_ids);

    ASSERT( imsic_cfg.nr_hw_eix < BITS_TO_UINT_64(IMSIC_MAX_ID) );

    return 0;

imsic_init_err:
    xfree(imsic_cfg.mmios);

    return rc;
}
