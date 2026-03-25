/* SPDX-License-Identifier: GPL-2.0-only */

#include <xen/bitmap.h>
#include <xen/errno.h>
#include <xen/init.h>
#include <xen/sched.h>
#include <xen/sections.h>
#include <xen/sched.h>
#include <xen/spinlock.h>
#include <xen/types.h>
#include <xen/xvmalloc.h>

#include <asm/aia.h>
#include <asm/cpufeature.h>
#include <asm/csr.h>
#include <asm/current.h>
#include <asm/imsic.h>
#include <asm/riscv_encoding.h>

/*
 * Bitmap for each physical cpus to detect which VS (guest)
 * interrupt file id was used.
 */
DEFINE_PER_CPU(struct vgein_bmp, vgein_bmp);

static bool __ro_after_init is_aia_available;

bool aia_available(void)
{
    return is_aia_available;
}

int __init vgein_init(unsigned int cpu)
{
    struct vgein_bmp *vgein = &per_cpu(vgein_bmp, cpu);

    csr_write(CSR_HGEIE, -1UL);
    vgein->geilen = flsl(csr_read(CSR_HGEIE));
    csr_write(CSR_HGEIE, 0);
    if ( vgein->geilen )
        vgein->geilen--;

    BUG_ON(!vgein->geilen);

    printk("cpu%d.geilen=%d\n", cpu, vgein->geilen);

    if ( !vgein->bmp )
    {
        vgein->bmp = xvzalloc_array(unsigned long, BITS_TO_LONGS(vgein->geilen));
        if ( !vgein->bmp )
            return -ENOMEM;
    }

    spin_lock_init(&vgein->lock);

    return 0;
}

static inline unsigned long aia_hvictl_value(bool ext_irq_pending)
{
    unsigned long hvictl;

    /*
     * HVICTL.IID == 9 and HVICTL.IPRIO == 0 represents
     * no interrupt in HVICTL.
     */

    hvictl = MASK_INSR(IRQ_S_EXT, HVICTL_IID_MASK);
    hvictl |= ext_irq_pending;
    return hvictl;
}

int __init aia_init(void)
{
    int rc = 0;

    if ( !riscv_isa_extension_available(NULL, RISCV_ISA_EXT_ssaia) )
        return -ENODEV;

    if ( (rc = vgein_init(0)) )
        return rc;

    is_aia_available = true;

    return rc;
}

unsigned int vgein_assign(struct vcpu *v)
{
    unsigned int vgein_id;

    struct vgein_bmp *vgein_bmp = &per_cpu(vgein_bmp, v->processor);
    unsigned long *bmp = vgein_bmp->bmp;
    unsigned long flags;

    spin_lock_irqsave(&vgein_bmp->lock, flags);
    vgein_id = bitmap_weight(bmp, vgein_bmp->geilen);

    /*
     * All vCPU guest interrupt files are used and we don't support a case
     * when number of vCPU on 1 pCPU is bigger then geilen.
     */
    ASSERT(vgein_id < vgein_bmp->geilen);

    bitmap_set(bmp, vgein_id, 1);

    vgein_bmp->owners[vgein_id] = v;

    spin_unlock_irqrestore(&vgein_bmp->lock, flags);

    /*
     * The vgein_id shouldn't be zero, as it will indicate that no guest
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
    vgein_id++;

#ifdef VGEIN_DEBUG
    printk("%s: %pv: vgein_id(%u), xen_cpu%d_bmp=%#lx\n",
           __func__, v, vgein_id, v->processor, *bmp);
#endif

    vcpu_guest_cpu_user_regs(v)->hstatus &= ~HSTATUS_VGEIN;
    vcpu_guest_cpu_user_regs(v)->hstatus |=
        MASK_INSR(vgein_id, HSTATUS_VGEIN);

    return vgein_id;
}

void vgein_release(struct vcpu *v, unsigned int vgen_id, unsigned long cpu)
{
    unsigned long flags;

    struct vgein_bmp *vgein_bmp = &per_cpu(vgein_bmp, cpu);

    spin_lock_irqsave(&vgein_bmp->lock, flags);
    bitmap_clear(vgein_bmp->bmp, vgen_id - 1, 1);
    vgein_bmp->owners[vgen_id - 1] = NULL;
    spin_unlock_irqrestore(&vgein_bmp->lock, flags);

#ifdef VGEIN_DEBUG
    printk("%s: vgein_id(%u), xen_cpu%d_bmp=%#lx\n",
           __func__, vgen_id, cpu, *vgein_bmp->bmp);
#endif

    vcpu_guest_cpu_user_regs(v)->hstatus &= ~HSTATUS_VGEIN;
}

void hgei_interrupt(void)
{
    unsigned long hgei_mask, flags;
    struct vgein_bmp *vgein = &this_cpu(vgein_bmp);

    hgei_mask = csr_read(CSR_HGEIP) & csr_read(CSR_HGEIE);
    csr_clear(CSR_HGEIE, hgei_mask);

    spin_lock_irqsave(&vgein->lock, flags);

    for_each_set_bit ( vs_guest_file_id, hgei_mask )
    {
        unsigned int owners_index = vs_guest_file_id - 1;

        /*
         * vs_guest_file_id shouldn't be zero, as it will indicate that no
         * guest external interrupt source is selected for VS-level external
         * interrupts.
         */
        BUG_ON(!vs_guest_file_id);

        if ( vgein->owners[owners_index] )
        {
            printk("kick ->%pv, hgei_mask(%#lx)\n",
                   vgein->owners[owners_index], hgei_mask);

            vcpu_kick(vgein->owners[owners_index]);
        }
    }

    spin_unlock_irqrestore(&vgein->lock, flags);
}

bool vcpu_aia_has_interrupts(const struct vcpu *vcpu, uint64_t mask)
{
    unsigned long seip;

    if ( !aia_available() )
        return false;

#ifdef CONFIG_RISCV_32
    #error "add support of RISCV32 for vcpu_aia_has_interrups()"
#endif

    seip = vcpu->arch.vsie;
    seip &= (unsigned long)mask;
    seip &= BIT(IRQ_S_EXT, UL);

    if ( !seip )
        return false;

    return imsic_has_interrupt(vcpu);
}

void vcpu_aia_update_hvip(const struct vcpu *v)
{
    if ( !aia_available() )
        return;

#ifdef CONFIG_RISCV_32
    #error "update hviph"
#endif

    csr_write(CSR_HVICTL, aia_hvictl_value(!!(v->arch.hvip & BIT(IRQ_VS_EXT, UL))));
}
