/* SPDX-License-Identifier: MIT */

/*
 * xen/arch/riscv/imsic.c
 *
 * RISC-V Incoming MSI Controller support
 *
 * (c) 2023 Microchip Technology Inc.
 * (c) 2024 Vates
 */

#include <xen/const.h>
#include <xen/device_tree.h>
#include <xen/errno.h>
#include <xen/init.h>
#include <xen/macros.h>
#include <xen/spinlock.h>
#include <xen/xmalloc.h>

#include <asm/imsic.h>

#define IMSIC_DISABLE_EIDELIVERY    0
#define IMSIC_ENABLE_EIDELIVERY     1
#define IMSIC_DISABLE_EITHRESHOLD   1
#define IMSIC_ENABLE_EITHRESHOLD    0

static struct imsic_config imsic_cfg;

#define imsic_csr_write(c, v)   \
do {                            \
    csr_write(CSR_SISELECT, c); \
    csr_write(CSR_SIREG, v);    \
} while (0)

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

void imsic_ids_local_delivery(bool enable)
{
    if ( enable )
    {
        imsic_csr_write(IMSIC_EITHRESHOLD, IMSIC_ENABLE_EITHRESHOLD);
        imsic_csr_write(IMSIC_EIDELIVERY, IMSIC_ENABLE_EIDELIVERY);
    }
    else
    {
        imsic_csr_write(IMSIC_EITHRESHOLD, IMSIC_DISABLE_EITHRESHOLD);
        imsic_csr_write(IMSIC_EIDELIVERY, IMSIC_DISABLE_EIDELIVERY);
    }
}

static void imsic_local_eix_update(unsigned long base_id, unsigned long num_id,
                                   bool pend, bool val)
{
    unsigned long i, isel, ireg;
    unsigned long id = base_id, last_id = base_id + num_id;

    while ( id < last_id )
    {
        isel = id / __riscv_xlen;
        isel *= __riscv_xlen / IMSIC_EIPx_BITS;
        isel += (pend) ? IMSIC_EIP0 : IMSIC_EIE0;

        ireg = 0;
        for ( i = id & (__riscv_xlen - 1);
              (id < last_id) && (i < __riscv_xlen);
              i++, id++ )
            ireg |= (1 << i);

        if ( val )
            imsic_csr_set(isel, ireg);
        else
            imsic_csr_clear(isel, ireg);
    }
}

void imsic_irq_enable(unsigned int hwirq)
{
    unsigned long flags;

    spin_lock_irqsave(&imsic_cfg.lock, flags);
    imsic_local_eix_update(hwirq, 1, false, true);
    spin_unlock_irqrestore(&imsic_cfg.lock, flags);
}

void imsic_irq_disable(unsigned int hwirq)
{
    unsigned long flags;

    spin_lock_irqsave(&imsic_cfg.lock, flags);
    imsic_local_eix_update(hwirq, 1, false, false);
    spin_unlock_irqrestore(&imsic_cfg.lock, flags);
}

const struct imsic_config *imsic_get_config(void)
{
    return &imsic_cfg;
}

static int __init imsic_get_parent_hartid(struct dt_device_node *node,
                                          unsigned int index,
                                          unsigned long *hartid)
{
    int res;
    unsigned long hart;
    struct dt_phandle_args args;

    /* Try the new-style interrupts-extended first */
    res = dt_parse_phandle_with_args(node, "interrupts-extended",
                                     "#interrupt-cells", index, &args);
    if (!res)
    {
        res = riscv_of_processor_hartid(args.np->parent, &hart);
        if ( res < 0 )
            return -EINVAL;

        *hartid = hart;
    }
    return res;
}


static int imsic_parse_node(struct dt_device_node *node,
                     unsigned int *nr_parent_irqs)
{
    int rc;
    unsigned int tmp;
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

int __init imsic_init(struct dt_device_node *node)
{
    int rc;
    unsigned long reloff, hartid;
    uint32_t nr_parent_irqs, index, nr_handlers = 0;
    paddr_t base_addr;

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
        rc = dt_device_get_address(node, i, &imsic_cfg.mmios[i].base_addr,
                                   &imsic_cfg.mmios[i].size);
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
        if ( base_addr != imsic_cfg.base_addr )
        {
            rc = -EINVAL;
            printk(XENLOG_ERR "%s: address mismatch for regset %d\n",
                   node->name, i);
            goto imsic_init_err;
        }
    }

    /* Configure handlers for target CPUs */
    for ( int i = 0; i < nr_parent_irqs; i++ )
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
        for ( int j = 0; imsic_cfg.nr_mmios; j++ )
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

    spin_lock_init(&imsic_cfg.lock);

    /* Enable local interrupt delivery */
    imsic_ids_local_delivery(true);

    imsic_cfg.is_used = true;

    return 0;

imsic_init_err:
    xfree(imsic_cfg.mmios);

    return rc;
}
