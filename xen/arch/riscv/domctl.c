#include <xen/bug.h>
#include <xen/errno.h>
#include <xen/guest_access.h>
#include <xen/hypercall.h>
#include <xen/iocap.h>
#include <xen/lib.h>
#include <xen/mm.h>
#include <xen/sched.h>
#include <xen/types.h>
#include <xsm/xsm.h>
#include <public/domctl.h>

static long set_address_size(struct domain *d, uint32_t address_size)
{
    if (address_size != 64)
        return -EINVAL;
    return 0;
}

void arch_get_domain_info(const struct domain *d,
                          struct xen_domctl_getdomaininfo *info)
{
    /* RISC-V uses G-stage hardware-assisted paging via hgatp */
    info->flags |= XEN_DOMINF_hap;

    /* GPA width depends on hgatp MODE: */
    info->gpaddr_bits = p2m_get_gpaddr_bits(d);
}

long arch_do_domctl(struct xen_domctl *domctl, struct domain *d,
                    XEN_GUEST_HANDLE_PARAM(xen_domctl_t) u_domctl)
{
    switch( domctl->cmd )
    {
        case XEN_DOMCTL_set_address_size:
            return set_address_size(d, domctl->u.address_size.size);
        default:
            return -ENOSYS;
    }
}

void arch_get_info_guest(struct vcpu *v, vcpu_guest_context_u c)
{
    WARN();
}

/*
 * Local variables:
 * mode: C
 * c-file-style: "BSD"
 * c-basic-offset: 4
 * tab-width: 4
 * indent-tabs-mode: nil
 * End:
 */
