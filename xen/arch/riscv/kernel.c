#include <xen/bug.h>
#include <xen/errno.h>
#include <xen/init.h>
#include <xen/types.h>

#include <asm/kernel.h>

int __init kernel_zimage_probe(struct kernel_info *info, paddr_t addr,
                               paddr_t size)
{
    BUG_ON("unimplented\n");
    return -EINVAL;
}