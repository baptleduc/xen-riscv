# SPDX-License-Identifier: GPL-2.0-only
"""Unit tests for RiscvTestMachine QEMU argument assembly."""

from __future__ import annotations

import riscv64_test_machine as rtm  # noqa: E402
from config import BinariesConfig, MachineConfig  # noqa: E402
from conftest import DEVICES  # noqa: E402
from config import _parse_device  # noqa: E402


def _binaries(tmp_path):
    paths = {}
    for name in ("qemu", "firmware", "xen"):
        p = tmp_path / name
        p.write_bytes(b"")
        paths[name] = str(p)
    return BinariesConfig(**paths)


def _machine_config(tmp_path, make_domu):
    return MachineConfig(
        name="machine",
        pcpu=4,
        memory=2048,
        domus=[make_domu(index=1), make_domu(kernel_addr=0xA0000000, index=2)],
        binaries=_binaries(tmp_path),
        devices=[_parse_device(d) for d in DEVICES],
        interrupt_controller="aplic-imsic",
        aia_guests=7,
        mmu_type="sv48",
        xen_bootargs="",
    )


def test_to_domu_qemu_args_emits_three_loaders(make_domu):
    domu = make_domu()
    args = list(rtm.RiscvTestMachine._to_domu_qemu_args(domu))

    assert args.count("-device") == 3
    assert f"loader,file={domu.kernel.path},addr=0x808ef000" in args
    assert f"loader,file={domu.initrd.path},addr=0x90400000" in args
    assert f"loader,file={domu.dt.dtb},addr=0x9a000000" in args


def test_machine_args_wires_firmware_kernel_and_dtb(tmp_path, make_domu):
    mc = _machine_config(tmp_path, make_domu)

    # Bypass QtbMachine.__init__; _machine_args only reads self.machine_conf.
    vm = object.__new__(rtm.RiscvTestMachine)
    vm.machine_conf = mc

    args = list(vm._machine_args(memory=2048, cpus=4))

    assert args[args.index("-bios") + 1] == str(mc.binaries.firmware)
    assert args[args.index("-kernel") + 1] == str(mc.binaries.xen)
    assert args[args.index("-dtb") + 1] == str(mc.dt.dtb)
    assert args[args.index("-m") + 1] == "2048"
    assert args[args.index("-smp") + 1] == "4"
    # Two DomUs -> six -device loader entries plus none elsewhere.
    assert args.count("-device") == 6
    assert f"loader,file={mc.domus[1].kernel.path},addr=0xa0000000" in args
