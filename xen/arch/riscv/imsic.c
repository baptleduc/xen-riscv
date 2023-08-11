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
#include <xen/spinlock.h>
#include <xen/bitops.h>
#include <xen/bitmap.h>
#include <xen/vmap.h>
#include <xen/cpumask.h>

#include <asm/imsic.h>

#define IMSIC_DISABLE_EIDELIVERY	0
#define IMSIC_ENABLE_EIDELIVERY		1
#define IMSIC_DISABLE_EITHRESHOLD	1
#define IMSIC_ENABLE_EITHRESHOLD	0

/* TODO: set max guest dynamically using DTS or other ways */ 
#define MAX_GUEST_FILE 7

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

struct imsic_mmio {
	paddr_t pa;
	void __iomem *va;
	unsigned long size;
};

struct imsic_priv {
	/* Global configuration common for all HARTs */
	struct imsic_global_config global;

	/* MMIO regions */
	u32 num_mmios;
	struct imsic_mmio *mmios;

	/* Mask for connected CPUs */
	struct cpumask lmask;

	/* Global state of interrupt identities */
	spinlock_t ids_lock;
	unsigned long *ids_used_bimap;
	unsigned long *ids_enabled_bimap;
	unsigned int *ids_target_cpu;
};

struct imsic_handler {
	/* Local configuration for given HART */
	struct imsic_local_config local;

	/* Pointer to private context */
	struct imsic_priv *priv;
};

struct guest_file {
	bool used;
	int domain_id;
};

static DEFINE_PER_CPU(struct imsic_handler, imsic_handlers);

static struct guest_file gf_pool[MAX_GUEST_FILE];

unsigned int imsic_guest_file_alloc(domid_t domain_id) {
	/* check if domain has already a guest file */
	for(unsigned int i = 0; i < MAX_GUEST_FILE; i++) {
		if(gf_pool[i].domain_id != -1 && gf_pool[i].domain_id == (int)domain_id) {
			return i + 1;
		} 
	}

	/* domain has no guest interrupt file, find the first free */
	for(int i = 0; i < MAX_GUEST_FILE; i++) {
		if(!gf_pool[i].used) {
			gf_pool[i].used = true;
			gf_pool[i].domain_id = domain_id;
			return i + 1;
		} 
	}
	return 0;
}

void imsic_guest_file_free(unsigned int guest_file) {
	if(gf_pool[guest_file].used) {
		gf_pool[guest_file].used = false;
		gf_pool[guest_file].domain_id = -1;
	} else {
		printk(XENLOG_WARNING "Try to free an already freed guest file\n");
	}
}

const struct imsic_global_config *imsic_get_global_config(void)
{
	struct imsic_handler *handler = &this_cpu(imsic_handlers);

	if (!handler || !handler->priv)
		return NULL;

	return &handler->priv->global;
}

const struct imsic_local_config *imsic_get_local_config(unsigned int cpu)
{
	struct imsic_handler *handler = &per_cpu(imsic_handlers, cpu);

	if (!handler || !handler->priv)
		return NULL;

	return &handler->local;
}

static int __init imsic_ids_init(struct imsic_priv *priv)
{
	int i;
	struct imsic_global_config *global = &priv->global;
	long size = BITS_TO_LONGS(global->nr_ids + 1);

	spin_lock_init(&priv->ids_lock);

	/* Allocate used bitmap */
	priv->ids_used_bimap = xzalloc_array(unsigned long, size);
	if (!priv->ids_used_bimap) {
		goto imsic_ids_init_err1;
	}

	/* Allocate enabled bitmap */
	priv->ids_enabled_bimap = xzalloc_array(unsigned long, size);
	if (!priv->ids_enabled_bimap) {
		goto imsic_ids_init_err2;
	}

	/* Allocate target CPU array */
	priv->ids_target_cpu = xzalloc_array(unsigned int, global->nr_ids + 1);
	if (!priv->ids_target_cpu) {
		goto imsic_ids_init_err3;
	}

	for (i = 0; i <= global->nr_ids; i++)
		priv->ids_target_cpu[i] = UINT_MAX;

	/* Reserve ID#0 because it is special and never implemented */
	bitmap_set(priv->ids_used_bimap, 0, 1);

	return 0;

imsic_ids_init_err3:
	xfree(priv->ids_enabled_bimap);
imsic_ids_init_err2:
	xfree(priv->ids_used_bimap);
imsic_ids_init_err1:
	return -ENOMEM;
}

int imsic_parse_node(struct dt_device_node *node)
{
	int rc, err = -EINVAL, i, nr_handlers = 0;
	struct imsic_priv *priv;
	struct imsic_global_config *global;
	struct imsic_mmio *mmio;
	struct imsic_handler *handler;
	paddr_t base_addr;
	uint64_t size;
	volatile uint32_t tmp, nr_parent_irqs;

	priv = xzalloc(struct imsic_priv);
	if (!priv) {
		return -ENOMEM;
	}
	global = &priv->global;

	/* Find number of parent interrupts */
	nr_parent_irqs = dt_number_of_irq(node);
	if (!nr_parent_irqs) {
		printk(XENLOG_ERR "%s: no parent irqs available\n", node->name);
		goto imsic_init_err1;
	}

	/* Find number of guest index bits in MSI address */
	rc = dt_property_read_u32(node, "riscv,guest-index-bits",
				  &global->guest_index_bits);
	if (!rc)
		global->guest_index_bits = 0;
	tmp = BITS_PER_LONG - IMSIC_MMIO_PAGE_SHIFT;
	if (tmp < global->guest_index_bits) {
		printk(XENLOG_ERR "%s: guest index bits too big\n", node->name);
		goto imsic_init_err1;
	}

	/* Find number of HART index bits */
	rc = dt_property_read_u32(node, "riscv,hart-index-bits",
				  &global->hart_index_bits);
	if (!rc) {
		/* Assume default value */
		global->hart_index_bits = fls(nr_parent_irqs);
		if (BIT(global->hart_index_bits, UL) < nr_parent_irqs)
			global->hart_index_bits++;
	}
	tmp = BITS_PER_LONG - IMSIC_MMIO_PAGE_SHIFT -
		  global->guest_index_bits;
	if (tmp < global->hart_index_bits) {
		printk(XENLOG_ERR "%s: HART index bits too big\n", node->name);
		goto imsic_init_err1;
	}

	/* Find number of group index bits */
	rc = dt_property_read_u32(node, "riscv,group-index-bits",
				  &global->group_index_bits);
	if (!rc)
		global->group_index_bits = 0;
	tmp = BITS_PER_LONG - IMSIC_MMIO_PAGE_SHIFT -
		  global->guest_index_bits - global->hart_index_bits;
	if (tmp < global->group_index_bits) {
		printk(XENLOG_ERR "%s: group index bits too big\n", node->name);
		goto imsic_init_err1;
	}

	/* Find first bit position of group index */
	tmp = IMSIC_MMIO_PAGE_SHIFT * 2;
	rc = dt_property_read_u32(node, "riscv,group-index-shift",
				  &global->group_index_shift);
	if (!rc)
		global->group_index_shift = tmp;
	if (global->group_index_shift < tmp) {
		printk(XENLOG_ERR "%s: group index shift too small\n", node->name);
		goto imsic_init_err1;
	}
	tmp = global->group_index_bits + global->group_index_shift - 1;
	if (tmp >= BITS_PER_LONG) {
		printk(XENLOG_ERR "%s: group index shift too big\n", node->name);
		goto imsic_init_err1;
	}

	/* Find number of interrupt identities */
	rc = dt_property_read_u32(node, "riscv,num-ids", &global->nr_ids);
	if (!rc) {
		printk(XENLOG_ERR "%s: number of interrupt identities not found\n",
			node->name);
		goto imsic_init_err1;
	}
	if ((global->nr_ids < IMSIC_MIN_ID) ||
		(global->nr_ids >= IMSIC_MAX_ID) ||
		((global->nr_ids & IMSIC_MIN_ID) != IMSIC_MIN_ID)) {
		printk(XENLOG_ERR "%s: invalid number of interrupt identities\n",
			node->name);
		goto imsic_init_err1;
	}

	/* Find number of guest interrupt identities */
	if (!dt_property_read_u32(node, "riscv,num-guest-ids", &global->nr_guest_ids))
		global->nr_guest_ids = global->nr_ids;
	if ((global->nr_guest_ids < IMSIC_MIN_ID) ||
		(global->nr_guest_ids >= IMSIC_MAX_ID) ||
		((global->nr_guest_ids & IMSIC_MIN_ID) != IMSIC_MIN_ID)) {
		printk(XENLOG_ERR "%s: invalid number of guest interrupt identities\n",
			node->name);
		goto imsic_init_err1;
	}

	/* Compute base address */
	rc = dt_device_get_address(node, 0, &global->base_addr, &size);
	if (rc || !global->base_addr) {
		printk(XENLOG_ERR "%s: first MMIO resource not found\n", node->name);
		goto imsic_init_err1;
	}
	global->base_addr &= ~(BIT(global->guest_index_bits +
				   global->hart_index_bits + IMSIC_MMIO_PAGE_SHIFT, UL) - 1);
	global->base_addr &= ~((BIT(global->group_index_bits, UL) - 1) <<
				   global->group_index_shift);

	/* Find number of MMIO register sets */
	while (!dt_device_get_address(node, priv->num_mmios, &base_addr, &size))
		priv->num_mmios++;

	/* Allocate MMIO register sets */
	priv->mmios = xzalloc_array(struct imsic_mmio, priv->num_mmios);
	if (!priv->mmios) {
		err = -ENOMEM;
		goto imsic_init_err1;
	}

	/* Parse and map MMIO register sets */
	for (i = 0; i < priv->num_mmios; i++) {
		mmio = &priv->mmios[i];
		rc = dt_device_get_address(node, i, &mmio->pa, &mmio->size);
		if (rc) {
			printk(XENLOG_ERR "%s:  unable to parse MMIO regset %d\n", node->name, i);
			goto imsic_init_err2;
		}
		base_addr = mmio->pa;
		base_addr &= ~(BIT(global->guest_index_bits + global->hart_index_bits +
					IMSIC_MMIO_PAGE_SHIFT, U) - 1);
		base_addr &= ~((BIT(global->group_index_bits, U) - 1)
					<< global->group_index_shift);
		if (base_addr != global->base_addr) {
			printk(XENLOG_ERR "%s:  address mismatch for regset %d\n", node->name, i);
			goto imsic_init_err2;
		}

		tmp = BIT(global->guest_index_bits, U) - 1;
		if ((mmio->size / IMSIC_MMIO_PAGE_SZ) & tmp) {
			printk(XENLOG_ERR "%s:  size mismatch for regset %d\n", node->name, i);
			goto imsic_init_err2;
		}

		mmio->va = ioremap(mmio->pa, mmio->size);
		if (!mmio->va) {
			printk(XENLOG_ERR "%s:  unable to map MMIO regset %d\n", node->name, i);
			err = -EIO;
			goto imsic_init_err2;
		}
	}

	/* Initialize interrupt identity management */
	rc = imsic_ids_init(priv);
	if (rc) {
		printk(XENLOG_ERR "%s: failed to initialize interrupt management\n",
			node->name);
		err = rc;
		goto imsic_init_err2;
	}

	/* Configure handlers for target CPUs */
	for (i = 0; i < nr_parent_irqs; i++) {
		unsigned long reloff;
		unsigned int hartid;
		int j;
		struct dt_raw_irq rirq;


		/* Give permission and map IRQs */
		rc = dt_device_get_raw_irq(node, i, &rirq);
		if ( rc )
		{
			printk(XENLOG_WARNING "%s: Unable to retrieve irq %d\n",
				node->name, i);
			continue;
		}

		/*
		 * Skip interrupt pages other than external interrupts for
		 * out privilege level.
		 */
		if (rirq.specifier[0] != IRQ_S_EXT) {
			printk(XENLOG_WARNING "%s: invalid hwirq for parent irq%d\n",
				node->name, i);
			continue;
		}

		rc = dt_property_read_u32(node, "reg", &hartid);
		if (!rc) {
			printk(XENLOG_WARNING "%s: hart ID for parent irq%d not found\n",
				node->name, i);
			continue;
		}

		/* Find MMIO location of MSI page */
		mmio = NULL;
		reloff = i * BIT(global->guest_index_bits, U) * IMSIC_MMIO_PAGE_SZ;
		for (j = 0; priv->num_mmios; j++) {
			if (reloff < priv->mmios[j].size) {
				mmio = &priv->mmios[j];
				break;
			}
			reloff -= priv->mmios[j].size;
		}
		if (!mmio) {
			printk(XENLOG_WARNING "%s: MMIO not found for parent irq%d not found\n",
				node->name, i);
			continue;
		}

		handler = &per_cpu(imsic_handlers, hartid);
		if (handler->priv) {
			printk(XENLOG_WARNING "%s: CPU%d handler already configured\n",
				node->name, hartid);
			goto done;
		}

		cpumask_set_cpu(hartid, &priv->lmask);
		handler->local.msi_pa = mmio->pa + reloff;
		handler->local.msi_va = mmio->va + reloff;
		handler->priv = priv;
done:
		nr_handlers++;
	}

	return 0;

imsic_init_err2:
	for (i = 0; i < priv->num_mmios; i++) {
		if (priv->mmios[i].va)
			iounmap(priv->mmios[i].va);
	}
	xfree(priv->mmios);
imsic_init_err1:
	xfree(priv);
	return err;
}

void __init imsic_init(void){
	for(int i = 0; i < MAX_GUEST_FILE; i++) {
		gf_pool[i].used = false;
		gf_pool[i].domain_id = -1;
	}
}
