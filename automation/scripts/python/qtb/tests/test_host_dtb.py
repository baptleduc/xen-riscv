# SPDX-License-Identifier: GPL-2.0-only
"""Tests for host_dtb device-tree generation."""

from __future__ import annotations

from unittest import mock

import pytest

import host_dtb
from blob import Blob
from config import DomuConfig, TestConfig


def _domu(make_file, *, vcpu=1, mmu="sv48", bootargs="rw root=/dev/ram"):
    return DomuConfig(
        kernel=Blob(path=make_file("Image.gz", 32), addr=0x808EF000),
        initrd=Blob(path=make_file("initrd.img", 64), addr=0x90400000),
        fdt=Blob(path=make_file("domu1.dtb", 16), addr=0x9A000000),
        vcpu=vcpu,
        bootargs=bootargs,
        mmu_type=mmu,
    )


def _testconfig(domus, *, ic="aplic-imsic", xen_bootargs="com1=poll"):
    return TestConfig(
        name="unit-test",
        pcpu=1,
        memory=2048,
        domus=domus,
        binaries=None,
        interrupt_controller=ic,
        xen_bootargs=xen_bootargs,
        mirror_console=False,
    )


# ---- _module_node ----

def test_module_node_without_bootargs():
    node = host_dtb._module_node(0x1000, 0x200,
                                 "multiboot,kernel", "multiboot,module")
    assert node.startswith("module@1000 {")
    assert 'compatible = "multiboot,kernel", "multiboot,module";' in node
    assert "reg = <0x1000 0x200>;" in node
    assert "bootargs" not in node


def test_module_node_with_bootargs():
    node = host_dtb._module_node(0xABC, 0x10, "multiboot,kernel",
                                 bootargs="console=ttyS0")
    assert 'bootargs = "console=ttyS0";' in node
    assert "module@abc {" in node  # address rendered in lowercase hex


# ---- _domain_node ----

def test_domain_node_contains_domu_attributes(make_file):
    domu = _domu(make_file, vcpu=2, mmu="sv39", bootargs="rw root=/dev/ram")
    node = host_dtb._domain_node(1, domu)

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


def test_domain_node_reg_uses_real_file_sizes(make_file):
    domu = _domu(make_file)
    node = host_dtb._domain_node(1, domu)
    # kernel file is 32 bytes -> 0x20 at the kernel load address.
    assert f"module@{domu.kernel.addr:x} {{" in node
    assert "reg = <0x808ef000 0x20>;" in node


# ---- render_xen_dts ----

def test_render_injects_domains_and_bootargs(make_file):
    tc = _testconfig([_domu(make_file), _domu(make_file)],
                     xen_bootargs="com1=poll sched=null")
    out = host_dtb.render_xen_dts(tc)

    assert host_dtb._DOMAINS_MARKER not in out  # marker consumed
    assert 'xen,xen-bootargs = "com1=poll sched=null";' in out
    assert "DOMU1 {" in out
    assert "DOMU2 {" in out


def test_render_unknown_interrupt_controller_raises(make_file):
    tc = _testconfig([_domu(make_file)], ic="does-not-exist")
    with pytest.raises(FileNotFoundError, match="does-not-exist"):
        host_dtb.render_xen_dts(tc)


def test_render_missing_marker_raises(make_file, tmp_path, monkeypatch):
    base = tmp_path / "host-aplic-imsic.dts"
    base.write_text("/dts-v1/;\n/ { /* no marker here */ };\n")
    monkeypatch.setattr(host_dtb, "DTS_DIR", tmp_path)

    tc = _testconfig([_domu(make_file)])
    with pytest.raises(RuntimeError, match="missing"):
        host_dtb.render_xen_dts(tc)


# ---- build_xen_fdt ----

def test_build_xen_fdt_compiles_rendered_source(make_file):
    tc = _testconfig([_domu(make_file)])
    rendered = host_dtb.render_xen_dts(tc)

    sentinel = object()
    with mock.patch.object(host_dtb.FDT, "from_text",
                           return_value=sentinel) as from_text:
        result = host_dtb.build_xen_fdt(tc)

    assert result is sentinel
    from_text.assert_called_once_with(rendered, name=tc.name)
