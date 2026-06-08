# SPDX-License-Identifier: GPL-2.0-only
"""Unit tests for RiscvTestMachine QEMU argument assembly."""

from __future__ import annotations

import pytest

pytest.importorskip("qemu.qtb", reason="qemu.qtb SDK not on path")

import riscv64_test_machine as rtm  # noqa: E402
from blob import Blob  # noqa: E402
from config import BinariesConfig, DomuConfig, TestConfig  # noqa: E402


def _domu(addr_base=0x808EF000):
    return DomuConfig(
        kernel=Blob(path="/b/Image.gz", addr=addr_base),
        initrd=Blob(path="/b/initrd.img", addr=0x90400000),
        fdt=Blob(path="/b/domu1.dtb", addr=0x9A000000),
        vcpu=1,
        bootargs="rw root=/dev/ram",
        mmu_type="sv48",
    )


def _binaries(tmp_path):
    # BinariesConfig.__post_init__ checks the paths exist, so back each
    # field with a real (empty) file under tmp_path.
    paths = {}
    for name in ("qemu", "firmware", "xen"):
        p = tmp_path / name
        p.write_bytes(b"")
        paths[name] = str(p)
    return BinariesConfig(**paths)


def _test_config(tmp_path, **overrides):
    base = dict(
        name="case",
        pcpu=4,
        memory=2048,
        domus=[_domu(), _domu(0xA0000000)],
        binaries=_binaries(tmp_path),
        interrupt_controller="aplic-imsic",
        mmu_type="sv48",
        xen_bootargs="",
        timeout=120,
    )
    base.update(overrides)
    return TestConfig(**base)


def test_to_domu_qemu_args_emits_three_loaders():
    args = list(rtm.RiscvTestMachine._to_domu_qemu_args(_domu()))

    assert args.count("-device") == 3
    assert "loader,file=/b/Image.gz,addr=0x808ef000" in args
    assert "loader,file=/b/initrd.img,addr=0x90400000" in args
    assert "loader,file=/b/domu1.dtb,addr=0x9a000000" in args


def test_machine_args_wires_firmware_kernel_and_dtb(tmp_path, monkeypatch):
    tc = _test_config(tmp_path, host_fdt="/b/host.dtb")
    # Bypass QtbMachine.__init__; _machine_args only reads self.test_conf.
    vm = object.__new__(rtm.RiscvTestMachine)
    vm.test_conf = tc
    vm._temp_dir = str(tmp_path)
    # host_fdt is preset, so the build is a no-op for arg assembly; stub it
    # out to avoid touching real dts sources / DomU files.
    monkeypatch.setattr(rtm, "build_device_trees", lambda tc, out_dir: None)

    args = list(vm._machine_args(memory=2048, cpus=4))

    assert args[args.index("-bios") + 1] == tc.binaries.firmware
    assert args[args.index("-kernel") + 1] == tc.binaries.xen
    assert args[args.index("-dtb") + 1] == "/b/host.dtb"
    assert args[args.index("-m") + 1] == "2048"
    assert args[args.index("-smp") + 1] == "4"
    # Two DomUs -> six -device loader entries plus none elsewhere.
    assert args.count("-device") == 6
    assert "loader,file=/b/Image.gz,addr=0xa0000000" in args


def test_from_testconfig_wires_init_and_instance(monkeypatch, tmp_path):
    captured = {}

    # Replace QtbMachine.__init__ (the super) so no real QEMU machine is
    # created; RiscvTestMachine.__init__ still runs and sets test_conf.
    # Device trees are built lazily in _machine_args, not here.
    def fake_init(self, *, memory, cpus, mirror_console, timeout,
                  num_extra_consoles, log_dir):
        captured.update(
            memory=memory, cpus=cpus, mirror_console=mirror_console,
            timeout=timeout, num_extra_consoles=num_extra_consoles,
            log_dir=log_dir,
        )

    monkeypatch.setattr(rtm.QtbMachine, "__init__", fake_init)

    tc = _test_config(tmp_path, host_fdt=None)

    vm = rtm.RiscvTestMachine.from_testconfig(tc)

    assert isinstance(vm, rtm.RiscvTestMachine)
    assert vm.test_conf is tc  # set on the instance
    assert captured == dict(
        memory=2048, cpus=4, mirror_console=False, timeout=120,
        num_extra_consoles=2, log_dir=None,
    )
