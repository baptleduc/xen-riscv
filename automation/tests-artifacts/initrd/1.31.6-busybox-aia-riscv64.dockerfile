from --platform=linux/amd64 archlinux
label maintainer.name="the xen project" \
      maintainer.email="xen-devel@lists.xenproject.org"

# packages needed for the build
run pacman --noconfirm --needed -syu \
    base-devel \
    riscv64-linux-gnu-gcc

# add compiler path
env cross_compile=riscv64-linux-gnu-

workdir /build

arg genext2fs_dir=genext2fs
arg busybox_dir=busybox
arg initrd_dir=$work_dir/initrd
arg rcs_file=$work_dir/rcs

arg genext2fs_ver=1.5.0
arg busybox_ver=1.36.1

run \
    mkdir -p $genext2fs_dir && \
    curl -fsslo https://github.com/bestouff/genext2fs/archive/v$genext2fs_ver.tar.gz && \
    tar -xf v$genext2fs_ver.tar.gz -c $genext2fs_dir --strip-components=1 && \
    cd $genext2fs_dir && \
    ./autogen.sh && \
    ./configure && \
    make && \
    make install

run \
    mkdir -p $busybox_dir && \
    curl -fsslo https://busybox.net/downloads/busybox-$busybox_ver.tar.bz2 && \
    tar -xf busybox-$busybox_ver.tar.bz2 -c $busybox_dir --strip-components=1 && \
    cd $busybox_dir && \
    make defconfig && \
    sed "/config_static\b/s/.*/config_static=y/" -i .config && \
    sed -i '/config_tc\b/s/.*/# config_tc is not set/' .config && \
    make -j$(grep -c '^processor' /proc/cpuinfo) && \
    make install config_prefix=$initrd_dir

run \
    echo -e "echo \"hello risc-v world!\"\nmount -t proc proc /proc\nmount -t sysfs sysfs /sys\n" > $rcs_file && \
    echo -e "echo \"test\"\n" >> $rcs_file && \
    echo -e "echo 0 > /sys/devices/platform/passthrough/e000000.fakedev-irq/trigg\n" >> $rcs_file && \
    echo -e "echo 1 > /sys/devices/platform/passthrough/e000000.fakedev-irq/trigg\n" >> $rcs_file && \
    echo -e "echo 0 > /sys/devices/platform/passthrough/e001000.fakedev-irq/trigg\n" >> $rcs_file && \
    echo -e "echo 1 > /sys/devices/platform/passthrough/e001000.fakedev-irq/trigg\n" >> $rcs_file && \
    echo -e "cat /proc/interrupts\n" >> $rcs_file && \
    echo -e "if [ \"\$(cat /proc/interrupts | grep 'fakedev-irq' | awk '{ if (\$2 == 1) print }' | wc -l)\" -eq 2 ]; then\n" >> $rcs_file  && \
    echo -e "    echo \"aia is ok\"\n" >> $rcs_file && \
    echo -e "else\n" >> $rcs_file && \
    echo -e "    echo \"not ok\"\n" >> $rcs_file && \
    echo -e "fi\n" >> $rcs_file && \
    echo -e "/bin/sh\n" >> $rcs_file && \
    chmod +x $rcs_file && \
    mkdir -p $initrd_dir/etc/init.d && \
    cp $rcs_file $initrd_dir/etc/init.d && \
    mkdir -p $initrd_dir/proc && \
    mkdir -p $initrd_dir/sys && \
    genext2fs -b 6500 -n 1024 -u -d $initrd_dir /initrd.img # can be 3500

run \
    rm -rf busybox* initrd genext2fs* rcs v$genext2fs_ver.tar.gz

