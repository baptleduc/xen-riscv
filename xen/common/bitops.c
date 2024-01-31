#include <xen/bitops.h>
#include <xen/bug.h>
#include <xen/init.h>

/* Hide a value from the optimiser. */
#define HIDE(x) ({ typeof(x) _x = x; asm volatile ("" : "+r"(_x)); _x; })

static int __init cf_check test_bitops(void)
{
    /* TODO.  These optimise out.  Figure out how to BUILD_BUG_ON() this. */
    BUG_ON(ffs(0) != 0);
    BUG_ON(ffs(1) != 1);
    BUG_ON(ffs(0x80000000U) != 32);

    /* Forced to use runtime logic. */
    BUG_ON(ffs(HIDE(0)) != 0);
    BUG_ON(ffs(HIDE(1)) != 1);
    BUG_ON(ffs(HIDE(0x80000000U)) != 32);

    /* TODO.  These optimise out.  Figure out how to BUILD_BUG_ON() this. */
    BUG_ON(ffsl(0) != 0);
    BUG_ON(ffsl(1) != 1);
    BUG_ON(ffsl(0x80000000U) != 32);
    // XXX somthing based on bits-per-long

    /* Forced to use runtime logic. */
    BUG_ON(ffsl(HIDE(0)) != 0);
    BUG_ON(ffsl(HIDE(1)) != 1);
    BUG_ON(ffsl(HIDE(0x80000000U)) != 32);
    // XXX somthing based on bits-per-long

    return 0;
}
__initcall(test_bitops);
