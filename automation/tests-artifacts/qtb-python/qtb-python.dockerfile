# syntax=docker/dockerfile:1
FROM platform=linux/amd64 debian:bookworm-slim
LABEL maintainer.name="The Xen Project" \
    maintainer.email="xen-devel@lists.xenproject.org"

ENV DEBIAN_FRONTEND=noninteractive

ARG QEMU_REPO=https://gitlab.com/baptleduc/qemu-amd.git
ARG QEMU_BRANCH=baptleduc/qtest-multi-console

RUN <<EOF
#!/bin/bash
    set -e

    apt-get update

    DEPS=(
        ca-certificates
        device-tree-compiler
        git
        # QEMU runtime shared libraries (qemu-system-riscv64 is dynamically
        # linked against glib + pixman; built with everything else disabled).
        libglib2.0-0
        libpixman-1-0
        python3
        python3-pip
        python3-venv
        python3-yaml
    )

    apt-get -y --no-install-recommends install "${DEPS[@]}"

    # Clone only the python/ tree from the patched QEMU fork to install the
    # qemu.qtb package (qtest/console helpers used by the qtb test framework).
    git clone --branch "$QEMU_BRANCH" --depth 1 --single-branch \
        "$QEMU_REPO" /tmp/qemu

    pip install --break-system-packages /tmp/qemu/python[qtb]

    rm -rf /tmp/qemu
    rm -rf /var/lib/apt/lists/*
EOF
