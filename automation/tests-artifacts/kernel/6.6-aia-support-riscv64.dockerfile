from --platform=linux/amd64 archlinux
label maintainer.name="the xen project" \
      maintainer.email="xen-devel@lists.xenproject.org"

# packages needed for the build
run pacman --noconfirm --needed -syu \
    base-devel \
    riscv64-linux-gnu-gcc \
    git \
    bc

# add compiler path
env cross_compile=riscv64-linux-gnu-

user root
workdir /build

arg arch=riscv

run \
    git clone --branch riscv_aia_v10 --depth 1 --single-branch https://github.com/avpatel/linux.git && \
    cd linux && \
    echo 'from dace965b74e3d6988d32820e5e51c2496751dd8a mon sep 17 00:00:00 2001' > fakedev.patch && \
    echo 'message-id: <dace965b74e3d6988d32820e5e51c2496751dd8a.1706115523.git.oleksii.kurochko@gmail.com>' >> fakedev.patch && \
    echo 'from: oleksii kurochko <oleksii.kurochko@gmail.com>' >> fakedev.patch && \
    echo 'date: wed, 24 jan 2024 18:56:53 +0200' >> fakedev.patch && \
    echo 'subject: [patch] riscv: add fakedev driver' >> fakedev.patch && \
    echo '' >> fakedev.patch && \
    echo 'the patch adds a driver for a device to test that passthrough' >> fakedev.patch && \
    echo 'is working fine for the case of aplic, imsic virtualization.' >> fakedev.patch && \
    echo '' >> fakedev.patch && \
    echo 'to test that interrupts are recieved:' >> fakedev.patch && \
    echo 'from the guest, once you have the console you can trigger an interrupt using this command:' >> fakedev.patch && \
    echo 'there are two devices in case you want to test it with 2 domus, one device per dom.' >> fakedev.patch && \
    echo '' >> fakedev.patch && \
    echo 'device with address e000000' >> fakedev.patch && \
    echo 'echo 0 > /sys/devices/platform/passthrough/e000000.fakedev-irq/trigg for interrupt 12' >> fakedev.patch && \
    echo 'echo 1 > /sys/devices/platform/passthrough/e000000.fakedev-irq/trigg for interrupt 13' >> fakedev.patch && \
    echo '' >> fakedev.patch && \
    echo 'device with address e001000' >> fakedev.patch && \
    echo 'echo 0 > /sys/devices/platform/passthrough/e000000.fakedev-irq/trigg for interrupt 14' >> fakedev.patch && \
    echo 'echo 1 > /sys/devices/platform/passthrough/e000000.fakedev-irq/trigg for interrupt 15' >> fakedev.patch && \
    echo '' >> fakedev.patch && \
    echo 'in the guest passthrough dts add this node' >> fakedev.patch && \
    echo 'fakedev-irq@e000000 {' >> fakedev.patch && \
    echo '  compatible = "mchp,fakedev-irq";' >> fakedev.patch && \
    echo '  reg = <0x0 0xe000000 0x0 0x1000>;' >> fakedev.patch && \
    echo '  interrupt-parent = <&gic>;' >> fakedev.patch && \
    echo '  interrupts = <12 4 13 4>;' >> fakedev.patch && \
    echo '  xen,reg = <0x0 0xe000000 0x0 0x1000 0x0 0xe000000>;' >> fakedev.patch && \
    echo '  xen,force-assign-without-iommu;' >> fakedev.patch && \
    echo '};' >> fakedev.patch && \
    echo '' >> fakedev.patch && \
    echo 'or' >> fakedev.patch && \
    echo '' >> fakedev.patch && \
    echo 'fakedev-irq@e001000 {' >> fakedev.patch && \
    echo '  compatible = "mchp,fakedev-irq";' >> fakedev.patch && \
    echo '  reg = <0x0 0xe001000 0x0 0x1000>;' >> fakedev.patch && \
    echo '  interrupt-parent = <&gic>;' >> fakedev.patch && \
    echo '  interrupts = <14 4 15 4>;' >> fakedev.patch && \
    echo '  xen,reg = <0x0 0xe001000 0x0 0x1000 0x0 0xe001000>;' >> fakedev.patch && \
    echo '  xen,force-assign-without-iommu;' >> fakedev.patch && \
    echo '};' >> fakedev.patch && \
    echo '' >> fakedev.patch && \
    echo 'signed-off-by: oleksii kurochko <oleksii.kurochko@gmail.com>' >> fakedev.patch && \
    echo '---' >> fakedev.patch && \
    echo ' drivers/misc/makefile      |   1 +' >> fakedev.patch && \
    echo ' drivers/misc/fakedev-irq.c | 129 +++++++++++++++++++++++++++++++++++++' >> fakedev.patch && \
    echo ' 2 files changed, 130 insertions(+)' >> fakedev.patch && \
    echo ' create mode 100644 drivers/misc/fakedev-irq.c' >> fakedev.patch && \
    echo '' >> fakedev.patch && \
    echo 'diff --git a/drivers/misc/makefile b/drivers/misc/makefile' >> fakedev.patch && \
    echo 'index f2a4d1ff6..73d7ebe9e 100644' >> fakedev.patch && \
    echo '--- a/drivers/misc/makefile' >> fakedev.patch && \
    echo '+++ b/drivers/misc/makefile' >> fakedev.patch && \
    echo '@@ -67,3 +67,4 @@ obj-$(config_tmr_manager)      += xilinx_tmr_manager.o' >> fakedev.patch && \
    echo ' obj-$(config_tmr_inject)	+= xilinx_tmr_inject.o' >> fakedev.patch && \
    echo ' obj-$(config_tps6594_esm)	+= tps6594-esm.o' >> fakedev.patch && \
    echo ' obj-$(config_tps6594_pfsm)	+= tps6594-pfsm.o' >> fakedev.patch && \
    echo '+obj-y += fakedev-irq.o' >> fakedev.patch && \
    echo 'diff --git a/drivers/misc/fakedev-irq.c b/drivers/misc/fakedev-irq.c' >> fakedev.patch && \
    echo 'new file mode 100644' >> fakedev.patch && \
    echo 'index 000000000..abf7d3f01' >> fakedev.patch && \
    echo '--- /dev/null' >> fakedev.patch && \
    echo '+++ b/drivers/misc/fakedev-irq.c' >> fakedev.patch && \
    echo '@@ -0,0 +1,129 @@' >> fakedev.patch && \
    echo '+#include <linux/err.h>' >> fakedev.patch && \
    echo '+#include <linux/io.h>' >> fakedev.patch && \
    echo '+#include <linux/interrupt.h>' >> fakedev.patch && \
    echo '+#include <linux/kernel.h>' >> fakedev.patch && \
    echo '+#include <linux/module.h>' >> fakedev.patch && \
    echo '+#include <linux/of.h>' >> fakedev.patch && \
    echo '+#include <linux/platform_device.h>' >> fakedev.patch && \
    echo '+#include <linux/slab.h>' >> fakedev.patch && \
    echo '+#include <linux/sysfs.h>' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+/* register map */' >> fakedev.patch && \
    echo '+#define reg_irq_enable 0x0' >> fakedev.patch && \
    echo '+#define reg_irq_trigg  0x4' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+struct fakedev {' >> fakedev.patch && \
    echo '+    struct device *dev;' >> fakedev.patch && \
    echo '+    void __iomem *base;' >> fakedev.patch && \
    echo '+};' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+static ssize_t fakedev_irq_show_enabled(struct device *dev,' >> fakedev.patch && \
    echo '+              struct device_attribute *attr, char *buf)' >> fakedev.patch && \
    echo '+{' >> fakedev.patch && \
    echo '+    struct fakedev *dt = dev_get_drvdata(dev);' >> fakedev.patch && \
    echo '+    uint32_t val = readl_relaxed(dt->base + reg_irq_enable);' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+    return scnprintf(buf, page_size, "irqs bitmap: 0x%04x\n", val);' >> fakedev.patch && \
    echo '+}' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+static ssize_t fakedev_irq_store_trigg(struct device *dev,' >> fakedev.patch && \
    echo '+                struct device_attribute *attr,' >> fakedev.patch && \
    echo '+                const char *buf, size_t len)' >> fakedev.patch && \
    echo '+{' >> fakedev.patch && \
    echo '+    struct fakedev *dt = dev_get_drvdata(dev);' >> fakedev.patch && \
    echo '+    unsigned long val;' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+    if (kstrtoul(buf, 0, &val))' >> fakedev.patch && \
    echo '+        return -einval;' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+    printk("aaaaaaaaa\n");' >> fakedev.patch && \
    echo '+    writel_relaxed((uint32_t)val, dt->base + reg_irq_trigg);' >> fakedev.patch && \
    echo '+    return len;' >> fakedev.patch && \
    echo '+}' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+static device_attr(enabled, s_irugo, fakedev_irq_show_enabled, null);' >> fakedev.patch && \
    echo '+static device_attr(trigg, s_irugo | s_iwusr, null, fakedev_irq_store_trigg);' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+static struct attribute *fakedev_irq_attributes[] = {' >> fakedev.patch && \
    echo '+    &dev_attr_enabled.attr,' >> fakedev.patch && \
    echo '+    &dev_attr_trigg.attr,' >> fakedev.patch && \
    echo '+    null,' >> fakedev.patch && \
    echo '+};' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+static const struct attribute_group fakedev_irq_attr_group = {' >> fakedev.patch && \
    echo '+    .attrs = fakedev_irq_attributes,' >> fakedev.patch && \
    echo '+};' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+static irqreturn_t fakedev_irq_irq_handler(int irq, void *data)' >> fakedev.patch && \
    echo '+{' >> fakedev.patch && \
    echo '+    return irq_handled;' >> fakedev.patch && \
    echo '+}' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+static int fakedev_irq_probe(struct platform_device *pdev)' >> fakedev.patch && \
    echo '+{' >> fakedev.patch && \
    echo '+    struct device *dev = &pdev->dev;' >> fakedev.patch && \
    echo '+    struct resource *res;' >> fakedev.patch && \
    echo '+    struct fakedev *dt;' >> fakedev.patch && \
    echo '+    int ret, irq, res_num = 0;' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+    res = platform_get_resource(pdev, ioresource_mem, 0);' >> fakedev.patch && \
    echo '+    if (!res)' >> fakedev.patch && \
    echo '+        return -enomem;' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+    dt = devm_kzalloc(dev, sizeof(*dt), gfp_kernel);' >> fakedev.patch && \
    echo '+    if (!dt)' >> fakedev.patch && \
    echo '+        return -enomem;' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+    dt->dev = dev;' >> fakedev.patch && \
    echo '+    dt->base = devm_ioremap(dev, res->start, resource_size(res));' >> fakedev.patch && \
    echo '+    if (!dt->base)' >> fakedev.patch && \
    echo '+        return -einval;' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+    while ((irq = platform_get_irq_optional(pdev, res_num)) != -enxio) {' >> fakedev.patch && \
    echo '+        uint32_t reg_val;' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+        if (irq < 0)' >> fakedev.patch && \
    echo '+            return irq;' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+        ret = devm_request_irq(dev, irq, fakedev_irq_irq_handler, irqf_trigger_high, "fakedev-irq", dt);' >> fakedev.patch && \
    echo '+        if (ret) {' >> fakedev.patch && \
    echo '+            dev_err(dev, "request_irq() failed\n");' >> fakedev.patch && \
    echo '+            return ret;' >> fakedev.patch && \
    echo '+        }' >> fakedev.patch && \
    echo '+        reg_val = readl_relaxed(dt->base + reg_irq_enable);' >> fakedev.patch && \
    echo '+        writel_relaxed(reg_val | (1 << res_num), dt->base + reg_irq_enable);' >> fakedev.patch && \
    echo '+        dev_info(dt->dev, "interrupt %u enabled\n", irq);' >> fakedev.patch && \
    echo '+        res_num++;' >> fakedev.patch && \
    echo '+    }' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+    platform_set_drvdata(pdev, dt);' >> fakedev.patch && \
    echo '+    return sysfs_create_group(&dev->kobj, &fakedev_irq_attr_group);' >> fakedev.patch && \
    echo '+}' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+static int fakedev_irq_remove(struct platform_device *pdev)' >> fakedev.patch && \
    echo '+{' >> fakedev.patch && \
    echo '+    struct fakedev *dt = platform_get_drvdata(pdev);' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+    sysfs_remove_group(&dt->dev->kobj, &fakedev_irq_attr_group);' >> fakedev.patch && \
    echo '+    return 0;' >> fakedev.patch && \
    echo '+}' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+static const struct of_device_id fakedev_irq_of_match[] = {' >> fakedev.patch && \
    echo '+    { .compatible = "mchp,fakedev-irq", },' >> fakedev.patch && \
    echo '+    { }' >> fakedev.patch && \
    echo '+};' >> fakedev.patch && \
    echo '+module_device_table(of, fakedev_irq_of_match);' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+static struct platform_driver fakedev_irq_driver = {' >> fakedev.patch && \
    echo '+    .probe = fakedev_irq_probe,' >> fakedev.patch && \
    echo '+    .remove = fakedev_irq_remove,' >> fakedev.patch && \
    echo '+    .driver = {' >> fakedev.patch && \
    echo '+        .name = "fakedev-irq",' >> fakedev.patch && \
    echo '+        .of_match_table = fakedev_irq_of_match,' >> fakedev.patch && \
    echo '+    },' >> fakedev.patch && \
    echo '+};' >> fakedev.patch && \
    echo '+module_platform_driver(fakedev_irq_driver);' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '+module_description("fake device interrupts test driver");' >> fakedev.patch && \
    echo '+module_license("gpl");' >> fakedev.patch && \
    echo '+' >> fakedev.patch && \
    echo '-- ' >> fakedev.patch && \
    echo '2.43.0' >> fakedev.patch && \
    echo '' >> fakedev.patch && \
    git apply fakedev.patch  && \
    make arch=$arch defconfig && \
    sed "/config_blk_dev_ram\b/s/.*/config_blk_dev_ram=y/" -i .config && \
    sed "/config_riscv_sbi_v01\b/s/.*/config_riscv_sbi_v01=y/" -i .config && \
    echo "config_hvc_riscv_sbi=y" >> .config && \
    echo "config_serial_earlycon_riscv_sbi=y" >> .config && \
    echo "config_blk_dev_ram_count=16" >> .config && \
    echo "config_blk_dev_ram_size=2147483648" >> .config && \
    make arch=$arch -j$(nproc) image.gz  && \
    cp arch/$arch/boot/image.gz /

run \
    rm -rf linux

