# SPDX-License-Identifier: GPL-2.0-only
"""Shared pytest fixtures for the qtb unit tests."""

from __future__ import annotations

import pytest

from blob import Blob
from config import DomuConfig


@pytest.fixture
def make_file(tmp_path):
    """Return a factory creating a file of `size` bytes, yielding its path."""

    def _make(name: str, size: int = 16) -> str:
        p = tmp_path / name
        p.write_bytes(b"\0" * size)
        return str(p)

    return _make


@pytest.fixture
def make_domu():
    """Return a factory building a DomuConfig for tests.

    Pass `make_file` (the fixture) to back kernel/initrd/fdt with real files
    (needed by tests that stat or read them, e.g. host_dtb); omit it to use
    literal "/b/..." paths (fine where only the path string is asserted).
    """

    def _make(
        make_file=None,
        *,
        kernel_addr=0x808EF000,
        vcpu=1,
        mmu="sv48",
        bootargs="rw root=/dev/ram",
    ) -> DomuConfig:
        if make_file is not None:
            kernel = make_file("Image.gz", 32)
            initrd = make_file("initrd.img", 64)
            fdt = make_file("domu1.dtb", 16)
        else:
            kernel, initrd, fdt = "/b/Image.gz", "/b/initrd.img", "/b/domu1.dtb"
        return DomuConfig(
            kernel=Blob(path=kernel, addr=kernel_addr),
            initrd=Blob(path=initrd, addr=0x90400000),
            fdt=Blob(path=fdt, addr=0x9A000000),
            vcpu=vcpu,
            bootargs=bootargs,
            mmu_type=mmu,
        )

    return _make
