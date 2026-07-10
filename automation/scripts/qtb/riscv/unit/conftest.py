# SPDX-License-Identifier: GPL-2.0-only
"""Shared pytest fixtures for the qtb unit tests."""

from __future__ import annotations

from pathlib import Path

import pytest

from blob import Blob
from config import DomuConfig, _parse_device

# Raw catalog entries (as they appear under `devices:` in the YAML) and the
# parsed DeviceConfig catalog keyed by name, shared across the unit tests.
RAW_DEVICES = {
    "fakedev0": {"node": "fakedev-irq@e000000", "compatible": "mchp,fakedev-irq",
                 "addr": 0xE000000, "irqs": [15, 16], "type": 1},
    "fakedev1": {"node": "fakedev-irq@e001000", "compatible": "mchp,fakedev-irq",
                 "addr": 0xE001000, "irqs": [17, 18], "type": 1},
    "uart1": {"node": "serial@11001000", "compatible": "ns16550a",
              "addr": 0x11001000, "irqs": [11], "type": 4, "clock": 0x384000},
    "uart2": {"node": "serial@11002000", "compatible": "ns16550a",
              "addr": 0x11002000, "irqs": [12], "type": 4, "clock": 0x384000},
}
CATALOG = {name: _parse_device(name, d) for name, d in RAW_DEVICES.items()}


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
            devices=[CATALOG[k] for k in devices],
            index=index,
        )

    return _make
