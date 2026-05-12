from --platform=linux/amd64 archlinux
label maintainer.name="the xen project" \
      maintainer.email="xen-devel@lists.xenproject.org"

# packages needed for the build
run pacman --noconfirm --needed -syu \
    base-devel \
    riscv64-linux-gnu-gcc \
    bc

# add compiler path
env cross_compile=riscv64-linux-gnu-

user root
workdir /build

arg linux_version=6.4
arg arch=riscv

run \
    curl -fsslo https://cdn.kernel.org/pub/linux/kernel/v6.x/linux-"$linux_version".tar.xz && \
    tar xvjf linux-"$linux_version".tar.xz && \
    cd linux-"$linux_version" && \
    make arch=$arch defconfig && \
    sed "/config_blk_dev_ram\b/s/.*/config_blk_dev_ram=y/" -i .config && \
    sed "/config_riscv_sbi_v01\b/s/.*/config_riscv_sbi_v01=y/" -i .config && \
    echo "config_hvc_riscv_sbi=y" >> .config && \
    echo "config_blk_dev_ram_count=16" >> .config && \
    echo "config_blk_dev_ram_size=2147483648" >> .config && \
    make arch=$arch -j$(nproc) image.gz  && \
    cp arch/$arch/boot/image.gz /

run \
    rm -rf linux-"$linux_version"*

