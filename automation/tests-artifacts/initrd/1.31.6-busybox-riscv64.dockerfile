FROM --platform=linux/amd64 debian:bookworm-slim
LABEL maintainer.name="The Xen Project" \
      maintainer.email="xen-devel@lists.xenproject.org"

# Packages needed for the build
RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential \
    gcc-riscv64-linux-gnu \
    binutils-riscv64-linux-gnu \
    libc6-dev-riscv64-cross \
    curl \
    autoconf \
    automake \
    libtool \
    pkg-config \
    ca-certificates \
    && rm -rf /var/lib/apt/lists/*

# Add compiler path
ENV CROSS_COMPILE=riscv64-linux-gnu-

WORKDIR /build

ARG AIA=1
ARG WORK_DIR=/build
ARG GENEXT2FS_DIR=genext2fs
ARG BUSYBOX_DIR=busybox
ARG INITRD_DIR=$WORK_DIR/initrd

ARG RCS_FILE=$WORK_DIR/rcS

ARG GENEXT2FS_VER=1.5.0
ARG BUSYBOX_VER=1.36.1

RUN \
    mkdir -p $GENEXT2FS_DIR && \
    curl -fsSLO https://github.com/bestouff/genext2fs/archive/v$GENEXT2FS_VER.tar.gz && \
    tar -xf v$GENEXT2FS_VER.tar.gz -C $GENEXT2FS_DIR --strip-components=1 && \
    cd $GENEXT2FS_DIR && \
    ./autogen.sh && \
    ./configure && \
    make && \
    make install

RUN \
    mkdir -p $BUSYBOX_DIR && \
    curl -fsSLO https://busybox.net/downloads/busybox-$BUSYBOX_VER.tar.bz2 && \
    tar -xf busybox-$BUSYBOX_VER.tar.bz2 -C $BUSYBOX_DIR --strip-components=1 && \
    cd $BUSYBOX_DIR && \
    make defconfig && \
    sed "/CONFIG_STATIC\b/s/.*/CONFIG_STATIC=y/" -i .config && \
    sed -i '/CONFIG_TC\b/s/.*/# CONFIG_TC is not set/' .config && \
    make -j$(nproc) && \
    make install CONFIG_PREFIX=$INITRD_DIR

COPY rcS rcS_aia /scripts/

RUN \
    if [ "$AIA" = "1" ]; then cp /scripts/rcS_aia "$RCS_FILE"; else cp /scripts/rcS "$RCS_FILE"; fi && \
    chmod +x "$RCS_FILE" && \
    mkdir -p "$INITRD_DIR/etc/init.d" "$INITRD_DIR/proc" "$INITRD_DIR/sys" && \
    cp "$RCS_FILE" "$INITRD_DIR/etc/init.d" && \
    genext2fs -b 6500 -N 1024 -U -d "$INITRD_DIR" /initrd.img

RUN \
    rm -rf busybox* initrd genext2fs* rcS v$GENEXT2FS_VER.tar.gz

