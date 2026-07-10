# SPDX-License-Identifier: GPL-2.0-only
"""Shared pytest fixtures for the qtb unit tests."""

from __future__ import annotations

from pathlib import Path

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
def make_domu(make_file):
    """Return a factory building a DomuConfig for tests.

    DomuConfig compiles its partial device tree (DomuConfig.dt) for real via
    dtc, from `devices`/`addr`/`index`. kernel/initrd are backed by real files
    (via make_file) so tests that stat them work.
    """

    def _make(
        *,
        kernel_addr=0x808EF000,
        addr=0x9A000000,
        index=1,
        vcpu=1,
        mmu="sv48",
        bootargs="rw root=/dev/ram",
        devices=("fakedev0", "uart1"),
    ) -> DomuConfig:
        kernel = Path(make_file("Image.gz", 32))
        initrd = Path(make_file("initrd.img", 64))
        return DomuConfig(
            kernel=Blob(path=kernel, addr=kernel_addr),
            initrd=Blob(path=initrd, addr=0x90400000),
            vcpu=vcpu,
            bootargs=bootargs,
            mmu_type=mmu,
            addr=addr,
            devices=list(devices),
            index=index,
        )

    return _make
