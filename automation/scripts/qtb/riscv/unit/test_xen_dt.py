# SPDX-License-Identifier: GPL-2.0-only
"""Unit tests for xen_dt device-tree generation."""

from __future__ import annotations

from unittest import mock

import pytest

import xen_dt
from config import MachineConfig
from conftest import FAKEDEV0, UART1, DEVICES
from config import _parse_device


def _machineconfig(
    domus, *, ic="aplic-imsic", mmu_type="sv57", xen_bootargs="com1=poll"
):
    return MachineConfig(
        name="unit-test",
        pcpu=1,
        memory=2048,
        domus=domus,
        binaries=None,
        devices=[_parse_device(d) for d in DEVICES],
        interrupt_controller=ic,
        aia_guests=7,
        mmu_type=mmu_type,
        xen_bootargs=xen_bootargs,
    )


# ---- _domu_data ----


def test_domu_data_modules(make_domu):
    domu = make_domu(vcpu=2, mmu="sv39", bootargs="rw root=/dev/ram")
    data = xen_dt._domu_data(1, 0x20, domu)

    assert data["index"] == 1
    assert data["vcpu"] == 2
    assert data["mmu_type"] == "sv39"

    mods = data["modules"]
    assert [m["compat"][0] for m in mods] == [
        "multiboot,kernel",
        "multiboot,ramdisk",
        "multiboot,device-tree",
    ]
    assert mods[0]["bootargs"] == "rw root=/dev/ram"
    assert "bootargs" not in mods[1]  # ramdisk/device-tree carry none
    assert mods[0]["size"] == 32  # real kernel file size (make_file)
    assert mods[2]["size"] == 0x20  # device-tree size passed in


# ---- _render_domu_dts ----


def test_render_domu_dts_renders_catalog_devices():
    out = xen_dt._render_domu_dts([_parse_device(FAKEDEV0), _parse_device(UART1)], "aplic-imsic")
    # fakedev0
    assert "fakedev-irq@e000000 {" in out
    assert 'compatible = "mchp,fakedev-irq";' in out
    assert "reg = <0x0 0xe000000 0x0 0x1000>;" in out
    assert "interrupts = <15 1 16 1>;" in out
    assert "xen,reg = <0x0 0xe000000 0x0 0x1000 0x0 0xe000000>;" in out
    assert 'xen,path = "/soc/fakedev-irq@e000000";' in out

    # uart1
    assert "serial@11001000 {" in out
    assert 'compatible = "ns16550a";' in out
    assert "reg = <0x0 0x11001000 0x0 0x1000>;" in out
    assert "interrupts = <11 4>;" in out
    assert "clock-frequency = <0x384000>;" in out
    assert 'xen,path = "/soc/serial@11001000";' in out


def test_render_domu_dts_plic_uses_single_cell():
    out = xen_dt._render_domu_dts([_parse_device(FAKEDEV0), _parse_device(UART1)], "plic")
    assert "#interrupt-cells = <1>;" in out
    assert "interrupts = <15 16>;" in out  # bare hwirqs, no trigger-type cell
    assert "interrupts = <11>;" in out


# ---- _render_xen_dts ----


def test_render_injects_domains_and_bootargs(make_domu):
    machine = _machineconfig(
        [make_domu(vcpu=2, index=1), make_domu(index=2)],
        xen_bootargs="com1=poll sched=null",
    )
    out = xen_dt._render_xen_dts(machine)

    assert 'xen,xen-bootargs = "com1=poll sched=null";' in out
    assert "DOMU1 {" in out
    assert "DOMU2 {" in out
    assert 'compatible = "xen,domain";' in out
    assert "memory = <0x0 0x40000>;" in out  # jinja default
    assert "cpus = <2>;" in out
    assert 'bootargs = "rw root=/dev/ram";' in out
    assert out.count("module@") == 6  # 3 modules per DomU


def test_render_injects_xen_mmu_type(make_domu):
    machine = _machineconfig([make_domu()], mmu_type="sv39")
    out = xen_dt._render_xen_dts(machine)

    assert 'mmu-type = "riscv,sv39";' in out


def test_render_xen_dts_plic_emits_plic_not_aplic(make_domu):
    machine = _machineconfig(
        [make_domu(interrupt_controller="plic")], ic="plic"
    )
    out = xen_dt._render_xen_dts(machine)

    assert "plic@c000000 {" in out
    assert 'compatible = "sifive,plic-1.0.0", "riscv,plic0";' in out
    assert "interrupt-parent = <&plic>;" in out
    assert "aplic@" not in out  # no APLIC/IMSIC nodes on a PLIC machine
    assert "imsics@" not in out
    assert "smaia" not in out  # AIA ISA extensions dropped for PLIC


# ---- build_domu_partial_device_tree / build_xen_device_tree ----


def test_build_domu_partial_device_tree_compiles(tmp_path):
    dts = tmp_path / "domu1.dts"
    dtb = tmp_path / "domu1.dtb"
    with (
        mock.patch.object(xen_dt, "temp_dir", return_value=tmp_path),
        mock.patch.object(xen_dt, "write_dts", return_value=dts) as write_dts,
        mock.patch.object(xen_dt, "compile_to_dtb", return_value=dtb) as compile_to_dtb,
    ):
        result = xen_dt.build_domu_partial_device_tree(
            [_parse_device(FAKEDEV0)], addr=0x9A000000, index=1, interrupt_controller="aplic-imsic"
        )

    write_dts.assert_called_once()
    assert write_dts.call_args.args[1] == "domu1"
    compile_to_dtb.assert_called_once_with(dts, tmp_path)
    assert result.dts == dts
    assert result.dtb == dtb
    assert result.addr == 0x9A000000


def test_build_xen_device_tree_compiles(make_domu, tmp_path):
    machine = _machineconfig([make_domu()])
    dts = tmp_path / "unit-test.dts"
    dtb = tmp_path / "unit-test.dtb"
    with (
        mock.patch.object(xen_dt, "temp_dir", return_value=tmp_path),
        mock.patch.object(xen_dt, "write_dts", return_value=dts) as write_dts,
        mock.patch.object(xen_dt, "compile_to_dtb", return_value=dtb) as compile_to_dtb,
    ):
        result = xen_dt.build_xen_device_tree(machine)

    write_dts.assert_called_once()
    assert write_dts.call_args.args[1] == machine.name
    compile_to_dtb.assert_called_once_with(dts, tmp_path)
    assert result.dts == dts
    assert result.dtb == dtb
