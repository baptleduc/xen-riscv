# SPDX-License-Identifier: GPL-2.0-only
"""Shared pytest fixtures for the qtb unit tests."""

from __future__ import annotations

from pathlib import Path

import pytest

from blob import Blob
from config import DomuConfig, _parse_device

# Raw device entries as they appear under `devices:` in the YAML.
FAKEDEV0 = {"node": "fakedev-irq@e000000", "compatible": "mchp,fakedev-irq",
            "addr": 0xE000000, "size": 0x1000, "irqs": [15, 16], "type": 1}
FAKEDEV1 = {"node": "fakedev-irq@e001000", "compatible": "mchp,fakedev-irq",
            "addr": 0xE001000, "size": 0x1000, "irqs": [17, 18], "type": 1}
UART1 = {"node": "serial@11001000", "compatible": "ns16550a",
         "addr": 0x11001000, "size": 0x1000, "irqs": [11], "type": 4, "clock": 0x384000}
UART2 = {"node": "serial@11002000", "compatible": "ns16550a",
         "addr": 0x11002000, "size": 0x1000, "irqs": [12], "type": 4, "clock": 0x384000}

DEVICES = [FAKEDEV0, FAKEDEV1, UART1, UART2]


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
        memory=(0x0, 0x40000),
        devices=(FAKEDEV0, UART1),
        interrupt_controller="aplic-imsic",
    ) -> DomuConfig:
        kernel = Path(make_file("Image.gz", 32))
        initrd = Path(make_file("initrd.img", 64))
        return DomuConfig(
            kernel=Blob(path=kernel, addr=kernel_addr),
            initrd=Blob(path=initrd, addr=0x90400000),
            vcpu=vcpu,
            bootargs=bootargs,
            mmu_type=mmu,
            memory=memory,
            addr=addr,
            devices=[_parse_device(d) for d in devices],
            index=index,
            interrupt_controller=interrupt_controller,
        )

    return _make
