#include <inttypes.h>
#include <assert.h>

#include <xen/xen.h>
#include <xen/io/protocols.h>
#include <xen-tools/common-macros.h>
#include "xg_private.h"



bool xc_dom_translated(const struct xc_dom_image *dom)
{
    /* TODO: */
    return true;
}

const char *xc_domain_get_native_protocol(xc_interface *xch,
                                          uint32_t domid)
{
    /* TODO: */
    return NULL;
}