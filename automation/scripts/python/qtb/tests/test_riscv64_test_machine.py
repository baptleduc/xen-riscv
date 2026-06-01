# SPDX-License-Identifier: GPL-2.0-only
"""Tests for RiscvTestMachine QEMU argument assembly.

These exercise only the pure argument-building logic; the heavy
QtbMachine.__init__ (which locates/launches QEMU) is bypassed via
object.__new__. Skipped entirely if the qemu.qtb SDK is unavailable.
"""

from __future__ import annotations

import types

import pytest

pytest.importorskip("qemu.qtb", reason="qemu.qtb SDK not on path")

import riscv64_test_machine as rtm  # noqa: E402
from blob import Blob  # noqa: E402
from config import DomuConfig  # noqa: E402


def _domu(addr_base=0x808EF000):
    return DomuConfig(
        kernel=Blob(path="/b/Image.gz", addr=addr_base),
        initrd=Blob(path="/b/initrd.img", addr=0x90400000),
        fdt=Blob(path="/b/domu1.dtb", addr=0x9A000000),
        vcpu=1,
        bootargs="rw root=/dev/ram",
        mmu_type="sv48",
    )


def test_to_domu_qemu_args_emits_three_loaders():
    args = list(rtm.RiscvTestMachine._to_domu_qemu_args(_domu()))

    assert args.count("-device") == 3
    assert "loader,file=/b/Image.gz,addr=0x808ef000" in args
    assert "loader,file=/b/initrd.img,addr=0x90400000" in args
    assert "loader,file=/b/domu1.dtb,addr=0x9a000000" in args


def test_machine_args_wires_firmware_kernel_and_dtb():
    tc = types.SimpleNamespace(
        binaries=types.SimpleNamespace(firmware="/b/fw.bin", xen="/b/xen"),
        host_fdt="/b/host.dtb",
        interrupt_controller="aplic-imsic",
        domus=[_domu(), _domu(0xA0000000)],
    )
    # Bypass QtbMachine.__init__; _machine_args only reads self.test_conf.
    vm = object.__new__(rtm.RiscvTestMachine)
    vm.test_conf = tc

    args = list(vm._machine_args(memory=2048, cpus=4))

    assert args[args.index("-bios") + 1] == "/b/fw.bin"
    assert args[args.index("-kernel") + 1] == "/b/xen"
    assert args[args.index("-dtb") + 1] == "/b/host.dtb"
    assert args[args.index("-m") + 1] == "2048"
    assert args[args.index("-smp") + 1] == "4"
    # Two DomUs -> six -device loader entries plus none elsewhere.
    assert args.count("-device") == 6
    assert "loader,file=/b/Image.gz,addr=0xa0000000" in args


def test_from_testconfig_builds_device_trees_and_instance(monkeypatch):
    built = []

    def fake_build(tc):
        built.append(tc)
        tc.host_fdt = "/b/host.dtb"
        return tc.host_fdt

    monkeypatch.setattr(rtm, "build_device_trees", fake_build)

    captured = {}

    # Replace QtbMachine.__init__ (the super) so no real QEMU machine is
    # created; RiscvTestMachine.__init__ still runs and sets test_conf.
    def fake_init(self, *, memory, cpus, mirror_console, timeout):
        captured.update(memory=memory, cpus=cpus,
                        mirror_console=mirror_console, timeout=timeout)

    monkeypatch.setattr(rtm.QtbMachine, "__init__", fake_init)

    tc = types.SimpleNamespace(
        name="case", memory=2048, pcpu=4,
        mirror_console=False, timeout=120, host_fdt=None)

    vm = rtm.RiscvTestMachine.from_testconfig(tc)

    assert isinstance(vm, rtm.RiscvTestMachine)
    assert vm.test_conf is tc             # set on the instance
    assert tc.host_fdt == "/b/host.dtb"   # built up front
    assert built == [tc]
    assert captured == dict(memory=2048, cpus=4,
                            mirror_console=False, timeout=120)
