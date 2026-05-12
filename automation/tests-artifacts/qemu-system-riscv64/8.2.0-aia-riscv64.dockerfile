from amd64/debian:unstable
label maintainer.name="the xen project" \
      maintainer.email="xen-devel@lists.xenproject.org"

env debian_frontend=noninteractive
env qemu_version=8.2.0-rc2
env user root

run mkdir /build
workdir /build

# build depends
run apt-get update && \
    apt-get --quiet --yes install \
        build-essential \
        curl \
        python3 \
        python3-pip \
        python3-elementpath \
        ninja-build \
        pkg-config \
        libglib2.0-dev \
        libpixman-1-dev \
        && \
    \
    curl -fsslo https://download.qemu.org/qemu-"$qemu_version".tar.xz && \
    tar xvjf qemu-"$qemu_version".tar.xz && \
    cd qemu-"$qemu_version" && \
    echo 'from a171498867f83b37898aab7ab483c23bafd22290 mon sep 17 00:00:00 2001' >> fakedev.patch && \
    echo 'message-id: <a171498867f83b37898aab7ab483c23bafd22290.1706179900.git.oleksii.kurochko@gmail.com>' >> fakedev.patch && \
    echo 'from: oleksii kurochko <oleksii.kurochko@gmail.com>' >> fakedev.patch && \
    echo 'date: fri, 19 jan 2024 14:48:23 +0200' >> fakedev.patch && \
    echo 'subject: [patch] qemu/riscv: add fakedev device for testing' >> fakedev.patch && \
    echo '' >> fakedev.patch && \
    echo 'signed-off-by: oleksii kurochko <oleksii.kurochko@gmail.com>' >> fakedev.patch && \
    echo '---' >> fakedev.patch && \
    echo ' hw/misc/kconfig               |   3 +' >> fakedev.patch && \
    echo ' hw/misc/fakedev-irq.c         | 104 ++++++++++++++++++++++++++++++++++' >> fakedev.patch && \
    echo ' hw/misc/meson.build           |   3 +' >> fakedev.patch && \
    echo ' hw/riscv/kconfig              |   1 +' >> fakedev.patch && \
    echo ' hw/riscv/virt.c               |  13 +++++' >> fakedev.patch && \
    echo ' include/hw/misc/fakedev-irq.h |  28 +++++++++' >> fakedev.patch && \
    echo ' include/hw/riscv/virt.h       |   4 +-' >> fakedev.patch && \
    echo ' 7 files changed, 155 insertions(+), 1 deletion(-)' >> fakedev.patch && \
    echo ' create mode 100644 hw/misc/fakedev-irq.c' >> fakedev.patch && \
    echo ' create mode 100644 include/hw/misc/fakedev-irq.h' >> fakedev.patch && \
    echo '' >> fakedev.patch && \
    echo 'diff --git a/hw/misc/kconfig b/hw/misc/kconfig' >> fakedev.patch && \
    echo 'index cc8a8c1418..cfbc720633 100644' >> fakedev.patch && \
    echo '--- a/hw/misc/kconfig' >> fakedev.patch && \
    echo '+++ b/hw/misc/kconfig' >> fakedev.patch && \
    echo '@@ -200,4 +200,7 @@ config iosb' >> fakedev.patch && \
    echo ' config xlnx_versal_trng' >> fakedev.patch && \
    echo '     bool' >> fakedev.patch && \
    echo ' ' >> fakedev.patch && \
    echo '+config fakedev_irq' >> fakedev.patch && \
    echo '+    bool' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo ' source macio/kconfig' >> fakedev.patch && \
    echo 'diff --git a/hw/misc/fakedev-irq.c b/hw/misc/fakedev-irq.c' >> fakedev.patch && \
    echo 'new file mode 100644' >> fakedev.patch && \
    echo 'index 0000000000..2db9a60ea8' >> fakedev.patch && \
    echo '--- /dev/null' >> fakedev.patch && \
    echo '+++ b/hw/misc/fakedev-irq.c' >> fakedev.patch && \
    echo '@@ -0,0 +1,104 @@' >> fakedev.patch && \
    echo '+#include "qemu/osdep.h"' >> fakedev.patch && \
    echo '+#include "hw/hw.h"' >> fakedev.patch && \
    echo '+#include "hw/irq.h"' >> fakedev.patch && \
    echo '+#include "hw/sysbus.h"' >> fakedev.patch && \
    echo '+#include "qemu/bitops.h"' >> fakedev.patch && \
    echo '+#include "qemu/log.h"' >> fakedev.patch && \
    echo '+#include "qapi/error.h"' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+#include "hw/misc/fakedev-irq.h"' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+static uint64_t fakedev_irq_read(void *opaque, hwaddr offset, unsigned size)' >> fakedev.patch && \
    echo '+{' >> fakedev.patch && \
    echo '+    fakedevirqstate *s = (fakedevirqstate *)opaque;' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+    if(size != sizeof(uint32_t)) {' >> fakedev.patch && \
    echo '+        fprintf(stderr, "wrong read access size %u\\n", size);' >> fakedev.patch && \
    echo '+        return ~(0ull);' >> fakedev.patch && \
    echo '+    }' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+    switch (offset) {' >> fakedev.patch && \
    echo '+        case reg_irq_enable:' >> fakedev.patch && \
    echo '+            return s->enabled;' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+        default:' >> fakedev.patch && \
    echo '+            break;' >> fakedev.patch && \
    echo '+    }' >> fakedev.patch && \
    echo '+    return ~(0ull);' >> fakedev.patch && \
    echo '+}' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+static void fakedev_irq_write(void *opaque, hwaddr offset, uint64_t value, unsigned size)' >> fakedev.patch && \
    echo '+{' >> fakedev.patch && \
    echo '+    fakedevirqstate *s = (fakedevirqstate *)opaque;' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+    if(size == sizeof(uint32_t)) {' >> fakedev.patch && \
    echo '+        switch (offset) {' >> fakedev.patch && \
    echo '+            case reg_irq_trigg:' >> fakedev.patch && \
    echo '+                if (value < fakedev_nb_irqs) {' >> fakedev.patch && \
    echo '+                    if((s->enabled & (1 << value))) {' >> fakedev.patch && \
    echo '+                        qemu_irq_pulse(s->irqs[value]);' >> fakedev.patch && \
    echo '+                    }' >> fakedev.patch && \
    echo '+                }' >> fakedev.patch && \
    echo '+                break;' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+            case reg_irq_enable:' >> fakedev.patch && \
    echo '+                    s->enabled = value;' >> fakedev.patch && \
    echo '+                break;' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+            default:' >> fakedev.patch && \
    echo '+                fprintf(stderr, "wrong register access at offset 0x%lx\\n", offset);' >> fakedev.patch && \
    echo '+                break;' >> fakedev.patch && \
    echo '+        }' >> fakedev.patch && \
    echo '+    } else {' >> fakedev.patch && \
    echo '+        fprintf(stderr, "wrong write access size %u\\n", size);' >> fakedev.patch && \
    echo '+    }' >> fakedev.patch && \
    echo '+}' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+static const memoryregionops fakedev_irq_ops = {' >> fakedev.patch && \
    echo '+    .read = fakedev_irq_read,' >> fakedev.patch && \
    echo '+    .write = fakedev_irq_write,' >> fakedev.patch && \
    echo '+    .endianness = device_native_endian,' >> fakedev.patch && \
    echo '+    .impl = {' >> fakedev.patch && \
    echo '+        .min_access_size = 4,' >> fakedev.patch && \
    echo '+        .max_access_size = 4,' >> fakedev.patch && \
    echo '+    },' >> fakedev.patch && \
    echo '+    .valid = {' >> fakedev.patch && \
    echo '+        .min_access_size = 4,' >> fakedev.patch && \
    echo '+        .max_access_size = 4,' >> fakedev.patch && \
    echo '+    }' >> fakedev.patch && \
    echo '+};' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+static void fakedev_irq_init(object *obj)' >> fakedev.patch && \
    echo '+{' >> fakedev.patch && \
    echo '+    fakedevirqstate *s = fakedev_irq(obj);' >> fakedev.patch && \
    echo '+    sysbusdevice    *d = sys_bus_device(obj);' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+    memory_region_init_io(&s->regs, obj, &fakedev_irq_ops, s,' >> fakedev.patch && \
    echo '+                          fakedev_irq_name, fakedev_irq_reg_size);' >> fakedev.patch && \
    echo '+    sysbus_init_mmio(d, &s->regs);' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+    for(int i =0; i < fakedev_nb_irqs; i++)' >> fakedev.patch && \
    echo '+        sysbus_init_irq(d, &s->irqs[i]);' >> fakedev.patch && \
    echo '+}' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+static void fakedev_irq_class_init(objectclass *klass, void *data)' >> fakedev.patch && \
    echo '+{' >> fakedev.patch && \
    echo '+    deviceclass *dc = device_class(klass);' >> fakedev.patch && \
    echo '+    dc->desc = fakedev_irq_name;' >> fakedev.patch && \
    echo '+}' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+static const typeinfo fakedev_irq_info = {' >> fakedev.patch && \
    echo '+    .name = fakedev_irq_name,' >> fakedev.patch && \
    echo '+    .parent = type_sys_bus_device,' >> fakedev.patch && \
    echo '+    .instance_size = sizeof(fakedevirqstate),' >> fakedev.patch && \
    echo '+    .instance_init = fakedev_irq_init,' >> fakedev.patch && \
    echo '+    .class_init = fakedev_irq_class_init,' >> fakedev.patch && \
    echo '+};' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+static void fakedev_irq_register_types(void)' >> fakedev.patch && \
    echo '+{' >> fakedev.patch && \
    echo '+    type_register_static(&fakedev_irq_info);' >> fakedev.patch && \
    echo '+}' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+type_init(fakedev_irq_register_types)' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo 'diff --git a/hw/misc/meson.build b/hw/misc/meson.build' >> fakedev.patch && \
    echo 'index 36c20d5637..c2629b1ab5 100644' >> fakedev.patch && \
    echo '--- a/hw/misc/meson.build' >> fakedev.patch && \
    echo '+++ b/hw/misc/meson.build' >> fakedev.patch && \
    echo "@@ -154,3 +154,6 @@ system_ss.add(when: 'config_sbsa_ref', if_true: files('sbsa_ec.c'))" >> fakedev.patch && \
    echo ' ' >> fakedev.patch && \
    echo ' # hppa devices' >> fakedev.patch && \
    echo " system_ss.add(when: 'config_lasi', if_true: files('lasi.c'))" >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+# fakedev-irq device' >> fakedev.patch && \
    echo "+system_ss.add(when: 'config_fakedev_irq', if_true: files('fakedev-irq.c'))" >> fakedev.patch && \
    echo 'diff --git a/hw/riscv/kconfig b/hw/riscv/kconfig' >> fakedev.patch && \
    echo 'index b6a5eb4452..b67e805990 100644' >> fakedev.patch && \
    echo '--- a/hw/riscv/kconfig' >> fakedev.patch && \
    echo '+++ b/hw/riscv/kconfig' >> fakedev.patch && \
    echo '@@ -45,6 +45,7 @@ config riscv_virt' >> fakedev.patch && \
    echo '     select fw_cfg_dma' >> fakedev.patch && \
    echo '     select platform_bus' >> fakedev.patch && \
    echo '     select acpi' >> fakedev.patch && \
    echo '+    select fakedev_irq' >> fakedev.patch && \
    echo ' ' >> fakedev.patch && \
    echo ' config shakti_c' >> fakedev.patch && \
    echo '     bool' >> fakedev.patch && \
    echo 'diff --git a/hw/riscv/virt.c b/hw/riscv/virt.c' >> fakedev.patch && \
    echo 'index d2eac24156..458a15b194 100644' >> fakedev.patch && \
    echo '--- a/hw/riscv/virt.c' >> fakedev.patch && \
    echo '+++ b/hw/riscv/virt.c' >> fakedev.patch && \
    echo '@@ -53,6 +53,7 @@' >> fakedev.patch && \
    echo ' #include "hw/display/ramfb.h"' >> fakedev.patch && \
    echo ' #include "hw/acpi/aml-build.h"' >> fakedev.patch && \
    echo ' #include "qapi/qapi-visit-common.h"' >> fakedev.patch && \
    echo '+#include "hw/misc/fakedev-irq.h"' >> fakedev.patch && \
    echo ' ' >> fakedev.patch && \
    echo ' /*' >> fakedev.patch && \
    echo '  * the virt machine physical address space used by some of the devices' >> fakedev.patch && \
    echo '@@ -103,6 +104,8 @@ static const memmapentry virt_memmap[] = {' >> fakedev.patch && \
    echo '     [virt_pcie_ecam] =    { 0x30000000,    0x10000000 },' >> fakedev.patch && \
    echo '     [virt_pcie_mmio] =    { 0x40000000,    0x40000000 },' >> fakedev.patch && \
    echo '     [virt_dram] =         { 0x80000000,           0x0 },' >> fakedev.patch && \
    echo '+    [virt_fakedev1_irq] =  { fakedev1_irq_base, fakedev_irq_reg_size },' >> fakedev.patch && \
    echo '+    [virt_fakedev2_irq] =  { fakedev2_irq_base, fakedev_irq_reg_size },' >> fakedev.patch && \
    echo ' };' >> fakedev.patch && \
    echo ' ' >> fakedev.patch && \
    echo ' /* pcie high mmio is fixed for rv32 */' >> fakedev.patch && \
    echo '@@ -1543,6 +1546,16 @@ static void virt_machine_init(machinestate *machine)' >> fakedev.patch && \
    echo '     }' >> fakedev.patch && \
    echo '     virt_flash_map(s, system_memory);' >> fakedev.patch && \
    echo ' ' >> fakedev.patch && \
    echo '+    sysbus_create_varargs(fakedev_irq_name, fakedev1_irq_base,' >> fakedev.patch && \
    echo '+                         qdev_get_gpio_in(mmio_irqchip, 12),' >> fakedev.patch && \
    echo '+                         qdev_get_gpio_in(mmio_irqchip, 13),' >> fakedev.patch && \
    echo '+                         null);' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+    sysbus_create_varargs(fakedev_irq_name, fakedev2_irq_base,' >> fakedev.patch && \
    echo '+                         qdev_get_gpio_in(mmio_irqchip, 14),' >> fakedev.patch && \
    echo '+                         qdev_get_gpio_in(mmio_irqchip, 15),' >> fakedev.patch && \
    echo '+                         null);' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '     /* load/create device tree */' >> fakedev.patch && \
    echo '     if (machine->dtb) {' >> fakedev.patch && \
    echo '         machine->fdt = load_device_tree(machine->dtb, &s->fdt_size);' >> fakedev.patch && \
    echo 'diff --git a/include/hw/misc/fakedev-irq.h b/include/hw/misc/fakedev-irq.h' >> fakedev.patch && \
    echo 'new file mode 100644' >> fakedev.patch && \
    echo 'index 0000000000..d6029e9f04' >> fakedev.patch && \
    echo '--- /dev/null' >> fakedev.patch && \
    echo '+++ b/include/hw/misc/fakedev-irq.h' >> fakedev.patch && \
    echo '@@ -0,0 +1,28 @@' >> fakedev.patch && \
    echo '+#define fakedev_nb_irqs 2' >> fakedev.patch && \
    echo '+#define fakedev_irq_base 12' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+#define fakedev_irq_reg_base   0xe000000' >> fakedev.patch && \
    echo '+#define fakedev_irq_reg_size   0x1000' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+#define create_dev(id) (fakedev_irq_reg_base + fakedev_irq_reg_size*id)' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+#define fakedev1_irq_base       create_dev(0)' >> fakedev.patch && \
    echo '+#define fakedev2_irq_base      create_dev(1)' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+#define fakedev_irq_name  "fakedev-irq"' >> fakedev.patch && \
    echo '+#define fakedev_irq(obj)  object_check(fakedevirqstate,(obj),fakedev_irq_name)' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+/* register map */' >> fakedev.patch && \
    echo '+#define reg_irq_enable 0x0' >> fakedev.patch && \
    echo '+#define reg_irq_trigg  0x4' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+typedef struct' >> fakedev.patch && \
    echo '+{' >> fakedev.patch && \
    echo '+    sysbusdevice     parent_obj;' >> fakedev.patch && \
    echo '+    memoryregion     regs;' >> fakedev.patch && \
    echo '+    qemu_irq         irqs[fakedev_nb_irqs];' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+    uint32_t enabled;' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+} fakedevirqstate;' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo 'diff --git a/include/hw/riscv/virt.h b/include/hw/riscv/virt.h' >> fakedev.patch && \
    echo 'index e5c474b26e..fa0733e4d1 100644' >> fakedev.patch && \
    echo '--- a/include/hw/riscv/virt.h' >> fakedev.patch && \
    echo '+++ b/include/hw/riscv/virt.h' >> fakedev.patch && \
    echo '@@ -82,7 +82,9 @@ enum {' >> fakedev.patch && \
    echo '     virt_pcie_mmio,' >> fakedev.patch && \
    echo '     virt_pcie_pio,' >> fakedev.patch && \
    echo '     virt_platform_bus,' >> fakedev.patch && \
    echo '-    virt_pcie_ecam' >> fakedev.patch && \
    echo '+    virt_pcie_ecam,' >> fakedev.patch && \
    echo '+    virt_fakedev1_irq,' >> fakedev.patch && \
    echo '+    virt_fakedev2_irq,' >> fakedev.patch && \
    echo ' };' >> fakedev.patch && \
    echo ' ' >> fakedev.patch && \
    echo ' enum {' >> fakedev.patch && \
    echo '-- ' >> fakedev.patch && \
    echo '2.43.0' >> fakedev.patch && \
    echo '' >> fakedev.patch && \
    patch -p1 < fakedev.patch && \
    ./configure                \
        --target-list=riscv64-softmmu \
        --enable-system        \
        --disable-bsd-user     \
        --disable-debug-info   \
        --disable-glusterfs    \
        --disable-gtk          \
        --disable-guest-agent  \
        --disable-linux-user   \
        --disable-sdl          \
        --disable-spice        \
        --disable-tpm          \
        --disable-vhost-net    \
        --disable-vhost-user   \
        --disable-virtfs       \
        --disable-vnc          \
        --disable-werror       \
        --disable-xen          \
        --disable-safe-stack   \
        --disable-libssh       \
        --disable-opengl       \
        --disable-tools        \
        --disable-virglrenderer  \
        --disable-stack-protector  \
        --disable-containers   \
        --disable-replication  \
        --disable-cloop        \
        --disable-dmg          \
        --disable-vvfat        \
        --disable-vdi          \
        --disable-parallels    \
        --disable-qed          \
        --disable-bochs        \
        --disable-qom-cast-debug  \
        --disable-vhost-vdpa   \
        --disable-vhost-kernel \
        --disable-qcow1        \
        --disable-live-block-migration \
    && \
    make -j$(nproc) && \
    cp ./build/qemu-system-riscv64 / && \
    cp ./pc-bios/opensbi-riscv64-generic-fw_dynamic.bin  / && \
    cd /build && \
    && \
    rm -rf qemu-"$qemu_version"* && \
    apt-get autoremove -y && \
    apt-get clean && \
    rm -rf /var/lib/apt/lists* /tmp/* /var/tmp/*
