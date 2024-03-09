#include <xen/bitops.h>
#include <xen/bug.h>
#include <xen/init.h>

/* Hide a value from the optimiser. */
#define HIDE(x) ({ typeof(x) _x = x; asm volatile ( "" : "+r" (_x) ); _x; })

/*
 * Check that fn(val) can be calcuated by the compiler, and that it gives the
 * expected answer.
 */
#define COMPILE_CHECK(fn, val, res)                                     \
    do {                                                                \
        if ( fn(val) != res )                                           \
            asm (".error \"Compile time check '" STR(fn(val) == res) "' failed\""); \
    } while ( 0 )

/*
 * Check that Xen's runtime logic for fn(val) gives the expected answer.  This
 * requires using HIDE() to prevent the optimiser from emitting the full
 * calculation.
 */
#define RUNTIME_CHECK(fn, val, res)             \
    do {                                        \
        BUG_ON(fn(HIDE(val)) != res);           \
    } while ( 0 )

/*
 * Perform compiletime and runtime checks for fn(val) == res.
 */
#define CHECK(fn, val, res)                     \
    do {                                        \
        COMPILE_CHECK(fn, val, res);            \
        RUNTIME_CHECK(fn, val, res);            \
    } while ( 0 )

static void test_ffs(void)
{
    /* unsigned int ffs(unsigned int) */
    CHECK(ffs, 0, 0);
    CHECK(ffs, 1, 1);
    CHECK(ffs, 0x80000000U, 32);

    /* unsigned int ffsl(unsigned long) */
    CHECK(ffsl, 0, 0);
    CHECK(ffsl, 1, 1);
    CHECK(ffsl, 1UL << (BITS_PER_LONG - 1), BITS_PER_LONG);
#if BITS_PER_LONG > 32
    CHECK(ffsl, 1UL << 32, 33);
#endif

    /*
     * unsigned int ffs64(uint64_t)
     *
     * 32-bit builds of Xen have to split this into two adjacent operations,
     * so test all interesting bit positions.
     */
    CHECK(ffs64, 0, 0);
    CHECK(ffs64, 1, 1);
    CHECK(ffs64, (uint64_t)0x0000000080000000, 32);
    CHECK(ffs64, (uint64_t)0x0000000100000000, 33);
    CHECK(ffs64, (uint64_t)0x8000000000000000, 64);
}

static int __init cf_check test_bitops(void)
{
    test_ffs();

    return 0;
}
__initcall(test_bitops);
