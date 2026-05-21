FROM --platform=linux/amd64 debian:trixie-slim AS builder
LABEL maintainer.name="The Xen Project" \
      maintainer.email="xen-devel@lists.xenproject.org"

ENV DEBIAN_FRONTEND=noninteractive

RUN <<EOF
#!/bin/bash
    apt-get update

    DEPS=(
        bc
        build-essential
        bzip2
        ca-certificates
        cpio
        diffutils
        file
        patch
        perl
        python3
        rsync
        unzip
        wget
    )
    apt-get -y --no-install-recommends install "${DEPS[@]}"
    rm -rf /var/lib/apt/lists/*
EOF

ARG BUILDROOT_VER=2024.02.9

RUN useradd -u 1000 -m builder && mkdir -p /build && chown builder:builder /build

USER builder
WORKDIR /build

RUN wget -q https://buildroot.org/downloads/buildroot-$BUILDROOT_VER.tar.gz && \
    tar -xf buildroot-$BUILDROOT_VER.tar.gz && \
    mv buildroot-$BUILDROOT_VER buildroot && \
    rm buildroot-$BUILDROOT_VER.tar.gz

COPY --chown=builder:builder busybox-riscv64.config rcS rcS_aia ./

# ARG AIA placed here so BUILDROOT_VER and download layers stay cached across AIA=0/1 switches
ARG AIA=1

RUN mkdir -p overlay/etc/init.d && \
    if [ "$AIA" = "1" ]; then \
        cp rcS_aia overlay/etc/init.d/rcS; \
    else \
        cp rcS overlay/etc/init.d/rcS; \
    fi && \
    chmod +x overlay/etc/init.d/rcS

RUN cat > buildroot-initrd.config <<'EOF'
BR2_riscv=y
BR2_RISCV_64=y
BR2_riscv_custom=y
BR2_RISCV_ISA_RVM=y
BR2_RISCV_ISA_RVA=y
BR2_RISCV_ISA_RVC=y
BR2_RISCV_ABI_LP64=y
BR2_TOOLCHAIN_BUILDROOT_MUSL=y
BR2_STATIC_LIBS=y
# BR2_LINUX_KERNEL is not set
BR2_PACKAGE_BUSYBOX=y
BR2_PACKAGE_BUSYBOX_CONFIG_FRAGMENT_FILES="/build/busybox-riscv64.config"
BR2_ROOTFS_OVERLAY="/build/overlay"
BR2_TARGET_ROOTFS_EXT2=y
BR2_TARGET_ROOTFS_EXT2_2=y
BR2_TARGET_ROOTFS_EXT2_SIZE="6500k"
EOF

WORKDIR /build/buildroot
RUN  \
    make BR2_DEFCONFIG=/build/buildroot-initrd.config defconfig && \
    make -j$(nproc) && \
    cp output/images/rootfs.ext2 /build/initrd.img

FROM busybox:uclibc
COPY --from=builder /build/initrd.img /initrd.img
