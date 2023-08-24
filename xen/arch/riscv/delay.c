#include <xen/lib.h>

#include <asm/processor.h>
#include <asm/time.h>

void udelay(unsigned long usecs)
{
//    TODO: to review, commented due to slow output on HW emulation platform
//    s_time_t deadline = get_s_time() + 1000 * (s_time_t) usecs;

//    while ( get_s_time() - deadline < 0 )
//        cpu_relax();
}
EXPORT_SYMBOL(udelay);
