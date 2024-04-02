/* SPDX-License-Identifier: GPL-2.0-only */

#include <xen/bug.h>
#include <xen/compile.h>
#include <xen/init.h>
#include <xen/mm.h>

#include <public/version.h>

#include <asm/early_printk.h>

void arch_get_xen_caps(xen_capabilities_info_t *info)
{
    BUG_ON("unimplemented");
}

/* Xen stack for bringing up the first CPU. */
unsigned char __initdata cpu0_boot_stack[STACK_SIZE]
    __aligned(STACK_SIZE);

#include <asm/cmpxchg.h>
#include <asm/atomic.h>

void __init noreturn start_xen(unsigned long bootcpu_id,
                               paddr_t dtb_addr)
{
    remove_identity_mapping();

    early_printk("Hello from C env\n");

    early_printk("All set up\n");

{
    uint64_t u64=0xAAAAAAAABBBBBBBB;
    uint32_t u32=*(uint32_t *)&u64;
    uint16_t u16=*(uint16_t *)&u64;

    uint8_t  u8 =*(uint8_t *)(((char*)&u64) + 3);

    printk("u64(0x%lx): 0x%lx\n", (unsigned long)&u64, u64);
    printk("u32(0x%lx): 0x%x\n", (unsigned long)&u32, u32);
    printk("u16(0x%lx): 0x%x\n", (unsigned long)&u16, u16);
    printk("u8(0x%lx): 0x%x\n", (unsigned long)&u8, u8);

    printk("xchgu64:old(0x%lx)->new(0x%lx)\n", xchg(&u64, 0xAAAAAAAAAAAAAAAA), u64);
    printk("xchgu32:old(0x%x)->new(0x%x)\n", xchg(&u32, 0xCCCCCCCC), u32);
    printk("xchgu16:old(0x%x)->new(0x%x)\n", xchg(&u16, 0xEEEE), u16);
    printk("xchgu8:old(0x%x)->new(0x%x)\n", xchg(&u8, 0xFF), u8);

    printk("u64(0x%lx): 0x%lx\n", (unsigned long)&u64, u64);
    printk("u32(0x%lx): 0x%x\n", (unsigned long)&u32, u32);
    printk("u16(0x%lx): 0x%x\n", (unsigned long)&u16, u16);
    printk("u8(0x%lx): 0x%x\n", (unsigned long)&u8, u8);

    printk("***********************************************\n");
}

{
    uint64_t u64=0xAAAAAAAABBBBBBBB;
    uint32_t u32=*(uint32_t *)&u64;
    uint16_t u16=*(uint16_t *)&u64;
    uint8_t  u8 =*(uint8_t *)(((char*)&u64) + 3);

    printk("u64(0x%lx): 0x%lx\n", (unsigned long)&u64, u64);
    printk("u32(0x%lx): 0x%x\n", (unsigned long)&u32, u32);
    printk("u16(0x%lx): 0x%x\n", (unsigned long)&u16, u16);
    printk("u8(0x%lx): 0x%x\n", (unsigned long)&u8, u8);

    printk("cmpxchgu64:old(0x%lx)->new(0x%lx)\n", cmpxchg(&u64, 0xAAAAAAAABBBBBBBB, 0xAAAAAAAAAAAAAAAA), u64);
    printk("cmpxchgu32:old(0x%x)->new(0x%x)\n", cmpxchg(&u32, 0xbbbbbbbb, 0xCCCCCCCC), u32);
    printk("cmpxchgu16:old(0x%x)->new(0x%x)\n", cmpxchg(&u16, 0xbbbb, 0xEEEE), u16);
    printk("cmpxchgu8:old(0x%x)->new(0x%x)\n", cmpxchg(&u8, 0xbb, 0xFF), u8);
    printk("cmpxchgu64:old(0x%lx)->new(0x%lx)\n", cmpxchg(&u64, 0xAAAAAAAABBBBBBBB, 0xCCCCCCCCCCCCCCCC), u64);

    printk("u64(0x%lx): 0x%lx\n", (unsigned long)&u64, u64);
    printk("u32(0x%lx): 0x%x\n", (unsigned long)&u32, u32);
    printk("u16(0x%lx): 0x%x\n", (unsigned long)&u16, u16);
    printk("u8(0x%lx): 0x%x\n", (unsigned long)&u8, u8);

    printk("***********************************************\n");
}

{
    uint8_t a8 = 0xAA;
    uint16_t a16 = 0xAAAA;
    uint32_t a32 = 0xAAAAAAAA;
    uint64_t a64 = 0xAAAAAAAAAAAAAAAA;

    printk(" a8: %x\n", read_atomic(&a8));
    printk("a16: %x\n", read_atomic(&a16));
    printk("a32: %x\n", read_atomic(&a32));
    printk("a64: %lx\n", read_atomic(&a64));

    write_atomic(&a8, 0xBB);
    write_atomic(&a16, 0xBB);
    write_atomic(&a32, 0xBB);
    write_atomic(&a64, 0xBB);

    printk(" a8: %x\n", read_atomic(&a8));
    printk("a16: %x\n", read_atomic(&a16));
    printk("a32: %x\n", read_atomic(&a32));
    printk("a64: %lx\n", read_atomic(&a64));

    add_sized(&a8, 0x1);
    add_sized(&a16, 0x1);
    add_sized(&a32, 0x1);
    add_sized(&a64, 0x1);

    printk(" a8: %x\n", read_atomic(&a8));
    printk("a16: %x\n", read_atomic(&a16));
    printk("a32: %x\n", read_atomic(&a32));
    printk("a64: %lx\n", read_atomic(&a64));

}

    for ( ;; )
        asm volatile ("wfi");

    unreachable();
}
