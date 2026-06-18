# SPDX-License-Identifier: GPL-2.0-only
"""Unit tests for RiscvTestMachine QEMU argument assembly."""

from __future__ import annotations

from pathlib import Path
from unittest import mock

import riscv64_test_machine as rtm  # noqa: E402
from config import BinariesConfig, MachineConfig  # noqa: E402
from host_dtb import DeviceTreesBlob  # noqa: E402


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
        domus=[make_domu(), make_domu(kernel_addr=0xA0000000)],
        binaries=_binaries(tmp_path),
        interrupt_controller="aplic-imsic",
        mmu_type="sv48",
        xen_bootargs="",
        timeout=120,
    )


def test_to_domu_qemu_args_emits_three_loaders(make_domu):
    dtb = Path("/b/domu1.dtb")
    args = list(rtm.RiscvTestMachine._to_domu_qemu_args(make_domu(), dtb))

    assert args.count("-device") == 3
    assert "loader,file=/b/Image.gz,addr=0x808ef000" in args
    assert "loader,file=/b/initrd.img,addr=0x90400000" in args
    assert "loader,file=/b/domu1.dtb,addr=0x9a000000" in args


def test_machine_args_wires_firmware_kernel_and_dtb(tmp_path, make_domu):
    mc = _machine_config(tmp_path, make_domu)

    # Bypass QtbMachine.__init__; _machine_args only reads self.machine_conf.
    vm = object.__new__(rtm.RiscvTestMachine)
    vm.machine_conf = mc

    trees = DeviceTreesBlob(
        host_dtb=Path("/b/host.dtb"),
        domu_dtbs=[Path("/b/d0.dtb"), Path("/b/d1.dtb")],
    )
    with mock.patch.object(rtm, "build_device_trees", return_value=trees):
        args = list(vm._machine_args(memory=2048, cpus=4))

    assert args[args.index("-bios") + 1] == str(mc.binaries.firmware)
    assert args[args.index("-kernel") + 1] == str(mc.binaries.xen)
    assert args[args.index("-dtb") + 1] == "/b/host.dtb"
    assert args[args.index("-m") + 1] == "2048"
    assert args[args.index("-smp") + 1] == "4"
    # Two DomUs -> six -device loader entries plus none elsewhere.
    assert args.count("-device") == 6
    assert "loader,file=/b/Image.gz,addr=0xa0000000" in args
