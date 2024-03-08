#include <xen/bitops.h>
#include <xen/bug.h>
#include <xen/init.h>

/* Hide a value from the optimiser. */
#define HIDE(x) ({ typeof(x) _x = x; asm volatile ("" : "+r"(_x)); _x; })

static int __init cf_check test_bitops(void)
{
    return 0;
}
__initcall(test_bitops);
