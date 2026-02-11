# syntax=docker/dockerfile:1
FROM --platform=linux/amd64 debian:trixie-slim
LABEL maintainer.name="Baptiste Le Duc"
LABEL maintainer.email="baptiste.leduc38@gmail.com"

WORKDIR /build

ARG GENEXT2FS_DIR=/build/genext2fs
ARG BUSYBOX_DIR=/build/busybox

ENV BINARIES_DIR=/build/binaries
ENV RCS_FILE=/build/rcS
ENV INITRD_DIR=/build/initrd
ENV XEN_ROOT=/build/xen
ENV XEN_DIST_DIR=/build/xen/dist

ARG GENEXT2FS_VER=1.5.0
ARG BUSYBOX_VER=1.36.1

ENV DEBIAN_FRONTEND=noninteractive
ENV CROSS_COMPILE=riscv64-linux-gnu-
ENV XEN_TARGET_ARCH=riscv64

RUN <<EOF
#!/bin/bash
set -e

dpkg --add-architecture riscv64
useradd --create-home user
apt-get -y update


DEPS=(
    # Xen build
    bison
    build-essential
    checkpolicy
    flex
    gcc-riscv64-linux-gnu

    # Tools
    zlib1g-dev:riscv64
    libyajl-dev:riscv64
    uuid-dev:riscv64
    libncurses-dev:riscv64
    python3-dev:riscv64
    python3-setuptools:riscv64
    wget
    curl
    ca-certificates
    automake

    # QEMU phase
    device-tree-compiler
    libpixman-1-dev
    libglib2.0-0t64

)

apt-get -y --no-install-recommends install "${DEPS[@]}"
rm -rf /var/lib/apt/lists/*
EOF

COPY Makefile .
COPY generate_dtb.sh .

COPY --from=registry.gitlab.com/xen-project/people/olkur/xen/tests-artifacts/kernel:6.4-riscv64 \
    /Image.gz \
    ${BINARIES_DIR}/Image.gz

# QEMU and OpenSBI
COPY --from=registry.gitlab.com/xen-project/people/olkur/xen/tests-artifacts/qemu-system-riscv64:8.2.0-riscv64 \
    /qemu-system-riscv64 \
    /opensbi-riscv64-generic-fw_dynamic.bin \
    ${BINARIES_DIR}/

# Build genext2fs 
WORKDIR ${GENEXT2FS_DIR}
RUN \
    curl -fsSLO https://github.com/bestouff/genext2fs/archive/v$GENEXT2FS_VER.tar.gz && \
    tar -xf v$GENEXT2FS_VER.tar.gz -C $GENEXT2FS_DIR --strip-components=1 && \
    cd $GENEXT2FS_DIR && \
    ./autogen.sh && \
    ./configure && \
    make && \
    make install

# Build busybox
WORKDIR ${BUSYBOX_DIR}
RUN \
    curl -fsSLO https://busybox.net/downloads/busybox-$BUSYBOX_VER.tar.bz2 && \
    tar -xf busybox-$BUSYBOX_VER.tar.bz2 -C $BUSYBOX_DIR --strip-components=1 && \
    cd $BUSYBOX_DIR && \
    make defconfig && \
    sed "/CONFIG_STATIC\b/s/.*/CONFIG_STATIC=y/" -i .config && \
    sed -i 's/CONFIG_TC=y/# CONFIG_TC is not set/' .config && \
    make -j$(grep -c '^processor' /proc/cpuinfo) && \
    make install CONFIG_PREFIX=$INITRD_DIR

# Copy the required libraries and tools to initrd
WORKDIR ${INITRD_DIR}
RUN \
    mkdir -p $INITRD_DIR/lib && \
    mkdir -p $INITRD_DIR/dist && \
    cp /usr/lib/ld-linux-riscv64-lp64d.so.1 ./lib/ && \
    cp /usr/lib/riscv64-linux-gnu/libc.so.6 ./lib/ && \
    cp /usr/lib/riscv64-linux-gnu/libuuid.so.1 ./lib/ && \
    cp /usr/lib/riscv64-linux-gnu/libncurses.so.6 ./lib/ && \
    cp /usr/lib/riscv64-linux-gnu/libz.so.1 ./lib/ && \
    cp /usr/lib/riscv64-linux-gnu/libyajl.so.2 ./lib/

WORKDIR /build