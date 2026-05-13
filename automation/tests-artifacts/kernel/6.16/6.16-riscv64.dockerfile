# syntax=docker/dockerfile:1
FROM --platform=linux/amd64 debian:bookworm-slim
LABEL maintainer.name="The Xen Project" \
      maintainer.email="xen-devel@lists.xenproject.org"

ENV DEBIAN_FRONTEND=noninteractive
ENV CROSS_COMPILE=riscv64-linux-gnu-

ARG ARCH=riscv
ARG AIA=1

RUN <<EOF
#!/bin/bash
    set -e

    apt-get update

    DEPS=(
        bc
        bison
        build-essential
        flex
        gcc-riscv64-linux-gnu
        git
        libelf-dev
        ca-certificates
    )

    apt-get -y --no-install-recommends install "${DEPS[@]}"
    rm -rf /var/lib/apt/lists/*
EOF

WORKDIR /build

COPY fakedev.patch /build/fakedev.patch
COPY defconfig /build/defconfig

RUN \
    git clone --branch v6.16 --depth 1 --single-branch https://github.com/torvalds/linux.git && \
    cd linux && \
    if [ "$AIA" = "1" ]; then \
        git apply /build/fakedev.patch; \
    fi && \
    cp /build/defconfig .config && \
    make ARCH=$ARCH -j$(nproc) Image.gz && \
    cp arch/$ARCH/boot/Image.gz /

RUN \
    rm -rf linux
