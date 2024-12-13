#include <xen/lib.h>
#include <xen/macros.h>
#include <xen/mm.h>
#include <xen/page-size.h>
#include <xen/sched.h>

#include <asm/cpufeature.h>
#include <asm/csr.h>
#include <asm/intc.h>
#include <asm/page.h>
#include <asm/p2m.h>
#include <asm/riscv_encoding.h>
#include <asm/vtimer.h>

struct domain *alloc_domain_struct(void)
{
    struct domain *d;
    BUILD_BUG_ON(sizeof(*d) > PAGE_SIZE);
    d = alloc_xenheap_pages(0, 0);
    if ( d == NULL )
        return NULL;

    clear_page(d);
    return d;
}

#define MAX_PAGES_PER_VCPU  1

struct vcpu *alloc_vcpu_struct(const struct domain *d)
{
    struct vcpu *v;

    BUILD_BUG_ON(sizeof(*v) > MAX_PAGES_PER_VCPU * PAGE_SIZE);
    v = alloc_xenheap_pages(get_order_from_bytes(sizeof(*v)), 0);
    if ( v != NULL )
    {
        unsigned int i;

        for ( i = 0; i < DIV_ROUND_UP(sizeof(*v), PAGE_SIZE); i++ )
            clear_page((void *)v + i * PAGE_SIZE);
    }

    return v;
}

static void vcpu_csr_init(struct vcpu *v)
{
    unsigned long hedeleg, hideleg, hstatus;

    hedeleg = 0;
    hedeleg |= (1U << CAUSE_MISALIGNED_FETCH);
    hedeleg |= (1U << CAUSE_FETCH_ACCESS);
    hedeleg |= (1U << CAUSE_ILLEGAL_INSTRUCTION);
    hedeleg |= (1U << CAUSE_MISALIGNED_LOAD);
    hedeleg |= (1U << CAUSE_LOAD_ACCESS);
    hedeleg |= (1U << CAUSE_MISALIGNED_STORE);
    hedeleg |= (1U << CAUSE_STORE_ACCESS);
    hedeleg |= (1U << CAUSE_BREAKPOINT);
    hedeleg |= (1U << CAUSE_USER_ECALL);
    hedeleg |= (1U << CAUSE_FETCH_PAGE_FAULT);
    hedeleg |= (1U << CAUSE_LOAD_PAGE_FAULT);
    hedeleg |= (1U << CAUSE_STORE_PAGE_FAULT);
    v->arch.hedeleg = hedeleg;

    hstatus = HSTATUS_SPV | HSTATUS_SPVP;
    v->arch.hstatus = hstatus;

    hideleg = MIP_VSTIP |  MIP_VSEIP | MIP_VSSIP;
    v->arch.hideleg = hideleg;

    v->arch.hie = hideleg;

    /* Enable all timers for guest */
    v->arch.hcounteren = -1UL;

    v->arch.henvcfg |= ENVCFG_STCE;

    if ( riscv_isa_extension_available(NULL, RISCV_ISA_EXT_SMSTATEEN) )
        /*
         * If the hypervisor extension is implemented, the same three bitsare
         * defined also in hypervisor CSR hstateen0 but concern only the state
         * potentially accessible to a virtual machine executing in privilege
         * modes VS and VU:
         *      bit 60 CSRs siselect and sireg (really vsiselect and vsireg)
         *      bit 59 CSRs siph and sieh (RV32 only) and stopi (really vsiph,
         *             vsieh, and vstopi)
         *      bit 58 all state of IMSIC guest interrupt files, including CSR
         *             stopei (really vstopei)
         * If one of these bits is zero in hstateen0, and the same bit is one
         * in mstateen0, then an attempt to access the corresponding state from
         * VS or VU-mode raises a virtual instruction exception.
        */
        v->arch.hstateen0 = SMSTATEEN0_AIA | SMSTATEEN0_IMSIC | SMSTATEEN0_SVSLCT;

    /* Enable floating point and other extensions for guest. */
    csr_clear(CSR_SSTATUS, SSTATUS_FS | SSTATUS_XS);
    csr_set(CSR_SSTATUS, SSTATUS_FS_INITIAL | SSTATUS_XS_INITIAL);
}

static void continue_new_vcpu(struct vcpu *prev)
{
    panic("%s: TBD\n", __func__);
}

int arch_vcpu_create(struct vcpu *v)
{
    int rc = 0;

    BUILD_BUG_ON( sizeof(struct cpu_info) > STACK_SIZE );

    v->arch.stack = alloc_xenheap_pages(STACK_ORDER, MEMF_node(vcpu_to_node(v)));
    if ( v->arch.stack == NULL )
        return -ENOMEM;

    v->arch.cpu_info = (struct cpu_info *)(v->arch.stack
                                           + STACK_SIZE
                                           - sizeof(struct cpu_info));

    /* Back reference to vcpu is used to access its processor field */
    memset(v->arch.cpu_info, 0, sizeof(*v->arch.cpu_info));

    v->arch.saved_context.sp = (register_t)v->arch.cpu_info;
    v->arch.saved_context.ra = (register_t)continue_new_vcpu;

    printk(XENLOG_INFO "Create vCPU with sp=0x%02lx, pc=0x%02lx, cpu_info(0x%lx)\n",
            v->arch.saved_context.sp, v->arch.saved_context.ra, (unsigned long)v->arch.cpu_info);

    vcpu_csr_init(v);

    /* no interruption controler for reserved domain */
    if ( v->domain->domain_id < DOMID_FIRST_RESERVED )
    {
        v->arch.vintc = intc_alloc_vintc(v);

        if ( !v->arch.vintc )
        {
            free_xenheap_pages(v->arch.stack, STACK_ORDER);
            return -ENOMEM;
        }
    }

    if ( (rc = vcpu_vtimer_init(v)) != 0 )
        goto fail;

    return rc;

 fail:
    arch_vcpu_destroy(v);
    return rc;
}

void arch_vcpu_destroy(struct vcpu *v)
{
    intc_free_vintc(v->arch.vintc);

    free_xenheap_pages(v->arch.stack, STACK_ORDER);

    vcpu_timer_destroy(v);
}

int arch_sanitise_domain_config(struct xen_domctl_createdomain *config)
{
    return 0;
}

int arch_domain_create(struct domain *d,
                       struct xen_domctl_createdomain *config,
                       unsigned int flags)
{
    int rc = 0;

    if ( is_idle_domain(d) )
        return 0;

    if ( (rc = p2m_init(d)) != 0)
        goto fail;

    if ( (rc = domain_vtimer_init(d, &config->arch)) != 0 )
        goto fail;

    return rc;

fail:
    d->is_dying = DOMDYING_dead;
    arch_domain_destroy(d);
    return rc;
}
