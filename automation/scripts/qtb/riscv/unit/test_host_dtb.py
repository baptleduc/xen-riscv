# SPDX-License-Identifier: GPL-2.0-only
"""Unit tests for host_dtb device-tree generation."""

from __future__ import annotations

from unittest import mock

import pytest

import host_dtb
from config import MachineConfig


def _machineconfig(
    domus, *, ic="aplic-imsic", mmu_type="sv57", xen_bootargs="com1=poll"
):
    return MachineConfig(
        name="unit-test",
        pcpu=1,
        memory=2048,
        domus=domus,
        binaries=None,
        interrupt_controller=ic,
        mmu_type=mmu_type,
        xen_bootargs=xen_bootargs,
        timeout=120,
    )


# ---- _module_node ----


def test_module_node_without_bootargs():
    node = host_dtb._module_node(0x1000, 0x200, "multiboot,kernel", "multiboot,module")
    assert node.startswith("module@1000 {")
    assert 'compatible = "multiboot,kernel", "multiboot,module";' in node
    assert "reg = <0x1000 0x200>;" in node
    assert "bootargs" not in node


def test_module_node_with_bootargs():
    node = host_dtb._module_node(
        0xABC, 0x10, "multiboot,kernel", bootargs="console=ttyS0"
    )
    assert 'bootargs = "console=ttyS0";' in node
    assert "module@abc {" in node  # address rendered in lowercase hex


# ---- _domain_node ----


def test_domain_node_contains_domu_attributes(make_file, make_domu):
    domu = make_domu(make_file, vcpu=2, mmu="sv39", bootargs="rw root=/dev/ram")
    node = host_dtb._domain_node(1, 0, domu)

    assert node.startswith("DOMU1 {")
    assert 'compatible = "xen,domain";' in node
    assert f"memory = {host_dtb._DOMU_MEMORY};" in node
    assert "cpus = <2>;" in node
    assert 'mmu-type = "riscv,sv39";' in node
    # three module nodes: kernel, ramdisk, device-tree
    assert "multiboot,kernel" in node
    assert "multiboot,ramdisk" in node
    assert "multiboot,device-tree" in node
    assert node.count("module@") == 3


def test_domain_node_reg_uses_real_file_sizes(make_file, make_domu):
    domu = make_domu(make_file)
    node = host_dtb._domain_node(1, 0x20, domu)
    assert f"module@{domu.kernel.addr:x} {{" in node
    assert "reg = <0x808ef000 0x20>;" in node


# ---- render_xen_dts ----


def test_render_injects_domains_and_bootargs(make_file, make_domu):
    machine = _machineconfig(
        [make_domu(make_file), make_domu(make_file)],
        xen_bootargs="com1=poll sched=null",
    )
    domu_dtbs = [make_file("domu0.dtb"), make_file("domu1.dtb")]
    out = host_dtb._render_xen_dts(machine, domu_dtbs)

    assert host_dtb._DOMAINS_MARKER not in out  # marker consumed
    assert 'xen,xen-bootargs = "com1=poll sched=null";' in out
    assert "DOMU1 {" in out
    assert "DOMU2 {" in out


def test_render_injects_xen_mmu_type(make_file, make_domu):
    machine = _machineconfig([make_domu(make_file)], mmu_type="sv39")
    out = host_dtb._render_xen_dts(machine, [make_file("domu0.dtb")])

    assert host_dtb._MMU_TYPE_MARKER not in out  # token consumed
    assert 'mmu-type = "riscv,sv39";' in out


def test_render_missing_host_dts_raises(make_file, make_domu):
    # An unknown interrupt controller maps to a host-<pcpu>smp-<ic>.dts that
    # does not exist on disk; rendering must fail rather than silently skip it.
    machine = _machineconfig([make_domu(make_file)], ic="does-not-exist")
    with pytest.raises(FileNotFoundError, match="does-not-exist"):
        host_dtb._render_xen_dts(machine, [])


def test_render_missing_marker_raises(make_file, make_domu, tmp_path, monkeypatch):
    base = tmp_path / "host-1smp-aplic-imsic.dts"
    base.write_text("/dts-v1/;\n/ { /* no marker here */ };\n")
    monkeypatch.setattr(host_dtb, "_DTS_DIR", str(tmp_path))

    machine = _machineconfig([make_domu(make_file)])
    with pytest.raises(RuntimeError, match="missing"):
        host_dtb._render_xen_dts(machine, [])


# ---- build_device_trees ----


def test_build_device_trees_compiles_domus_and_host(make_file, make_domu, tmp_path):
    domu = make_domu(make_file)
    machine = _machineconfig([domu])
    host_src = str(domu.fdt.path)  # reuse a real file so write_dts's path exists

    with (
        mock.patch.object(host_dtb, "temp_dir", return_value=tmp_path),
        mock.patch.object(host_dtb, "write_dts", return_value=host_src) as write_dts,
        mock.patch.object(
            host_dtb, "compile_to_dtb", side_effect=lambda src, out: src
        ) as compile_to_dtb,
    ):
        result = host_dtb.build_device_trees(machine)

    # Each DomU tree compiled, then the rendered host tree.
    assert compile_to_dtb.call_count == len(machine.domus) + 1
    write_dts.assert_called_once()
    assert write_dts.call_args.args[1] == machine.name
    assert compile_to_dtb.call_args_list[-1].args == (host_src, tmp_path)
    assert result.host_dtb == host_src
    assert result.domu_dtbs == [domu.fdt.path]
