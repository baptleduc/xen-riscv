# SPDX-License-Identifier: GPL-2.0-only
"""Unit tests for host_dtb device-tree generation."""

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


def _testconfig(domus, *, ic="aplic-imsic", mmu_type="sv57", xen_bootargs="com1=poll"):
    return TestConfig(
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
    tc = _testconfig(
        [_domu(make_file), _domu(make_file)], xen_bootargs="com1=poll sched=null"
    )
    out = host_dtb._render_xen_dts(tc)

    assert host_dtb._DOMAINS_MARKER not in out  # marker consumed
    assert 'xen,xen-bootargs = "com1=poll sched=null";' in out
    assert "DOMU1 {" in out
    assert "DOMU2 {" in out


def test_render_injects_xen_mmu_type(make_file):
    tc = _testconfig([_domu(make_file)], mmu_type="sv39")
    out = host_dtb._render_xen_dts(tc)

    assert host_dtb._MMU_TYPE_MARKER not in out  # token consumed
    assert 'mmu-type = "riscv,sv39";' in out


def test_render_missing_host_dts_raises(make_file):
    # An unknown interrupt controller maps to a host-<pcpu>smp-<ic>.dts that
    # does not exist on disk; rendering must fail rather than silently skip it.
    tc = _testconfig([_domu(make_file)], ic="does-not-exist")
    with pytest.raises(FileNotFoundError, match="does-not-exist"):
        host_dtb._render_xen_dts(tc)


def test_render_missing_marker_raises(make_file, tmp_path, monkeypatch):
    base = tmp_path / "host-1smp-aplic-imsic.dts"
    base.write_text("/dts-v1/;\n/ { /* no marker here */ };\n")
    monkeypatch.setattr(host_dtb, "DTS_DIR", tmp_path)

    tc = _testconfig([_domu(make_file)])
    with pytest.raises(RuntimeError, match="missing"):
        host_dtb._render_xen_dts(tc)


# ---- _aia_irqs_from_dts ----


def test_aia_irqs_from_dts_extracts_irq_cells(tmp_path):
    # A comment mentioning the node by name, plus an unrelated node with its
    # own interrupts, must not fool the extractor: it has to read the real
    # fakedev-irq node and drop the flag cells.
    dts = tmp_path / "domu.dts"
    dts.write_text(
        "/dts-v1/;\n"
        "/* the fakedev-irq@e000000 line lives in /passthrough */\n"
        "/ {\n"
        "    serial@11001000 {\n"
        "        interrupts = <11 4>;\n"
        "    };\n"
        "    fakedev-irq@e000000 {\n"
        '        compatible = "mchp,fakedev-irq";\n'
        "        interrupts = <15 1 16 1>;\n"
        "    };\n"
        "};\n"
    )
    assert host_dtb._aia_irqs_from_dts(str(dts)) == (15, 16)


def test_aia_irqs_from_dts_missing_node_raises(tmp_path):
    dts = tmp_path / "domu.dts"
    dts.write_text("/dts-v1/;\n/ { };\n")
    with pytest.raises(ValueError, match="not found"):
        host_dtb._aia_irqs_from_dts(str(dts))


# ---- build_device_trees ----


def test_build_device_trees_compiles_domus_and_host(make_file, tmp_path):
    domu = _domu(make_file)  # fdt is a .dtb -> compile_to_dtb passes through
    tc = _testconfig([domu])
    host_src = str(domu.fdt.path)  # reuse a real file so write_dts's path exists

    # Identity compile keeps the DomU .dtb path real so render_xen_dts can
    # stat it; the host source is written for real then "compiled". The DomU
    # fdt here is a stub .dtb with no fakedev node, so stub the IRQ scrape.
    with (
        mock.patch.object(
            host_dtb, "_aia_irqs_from_dts", return_value=(15, 16)
        ) as aia_irqs,
        mock.patch.object(host_dtb, "write_dts", return_value=host_src) as write_dts,
        mock.patch.object(
            host_dtb, "compile_to_dtb", side_effect=lambda src, out_dir: src
        ) as compile_to_dtb,
    ):
        host_dtb.build_device_trees(tc, tmp_path)

    # DomU tree compiled in place, then the rendered host tree.
    assert compile_to_dtb.call_count == len(tc.domus) + 1
    write_dts.assert_called_once()
    assert write_dts.call_args.args[1] == tc.name
    assert compile_to_dtb.call_args_list[-1].args == (host_src, tmp_path)
    # Results are stored on tc, not returned.
    assert tc.host_fdt == host_src
    assert aia_irqs.call_count == len(tc.domus)
    assert all(d.aia_irqs == (15, 16) for d in tc.domus)
