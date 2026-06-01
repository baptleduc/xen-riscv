# SPDX-License-Identifier: GPL-2.0-only
"""Tests for the YAML config parser."""

from __future__ import annotations

import types

import pytest
import yaml

import config
from config import (
    BinariesConfig,
    Config,
    DOMU_BOOTARGS_DEFAULT,
    MMU_TYPE_DEFAULT,
    _parse_blob,
    _parse_domu,
)


@pytest.fixture
def binaries(make_file):
    """Three existing binary paths plus the raw dict to build them from."""
    raw = {
        "qemu": make_file("qemu-system-riscv64"),
        "firmware": make_file("fw.bin"),
        "xen": make_file("xen"),
    }
    return raw


@pytest.fixture(autouse=True)
def stub_fdt_from_file(monkeypatch):
    """Avoid invoking dtc: FDT.from_file just echoes a .dtb path."""
    monkeypatch.setattr(
        config.FDT, "from_file",
        lambda path: types.SimpleNamespace(dtb=path + ".dtb"))


# ---- _parse_blob ----

def test_parse_blob_hex_address():
    b = _parse_blob({"path": "/k", "addr": "0x808ef000"})
    assert b.path == "/k"
    assert b.addr == 0x808EF000


def test_parse_blob_decimal_and_int_addresses():
    assert _parse_blob({"path": "/k", "addr": "256"}).addr == 256
    assert _parse_blob({"path": "/k", "addr": 256}).addr == 256


# ---- BinariesConfig validation ----

def test_binaries_config_accepts_existing_paths(binaries):
    cfg = BinariesConfig(**binaries)
    assert cfg.qemu == binaries["qemu"]


def test_binaries_config_rejects_missing_path(binaries, tmp_path):
    binaries["xen"] = str(tmp_path / "absent")
    with pytest.raises(FileNotFoundError, match="BinariesConfig.xen"):
        BinariesConfig(**binaries)


# ---- _parse_domu ----

def test_parse_domu_applies_defaults(make_file):
    raw = {
        "kernel": {"path": make_file("Image.gz"), "addr": "0x808ef000"},
        "initrd": {"path": make_file("initrd.img"), "addr": "0x90400000"},
        "fdt": {"path": make_file("domu1.dts"), "addr": "0x9a000000"},
        "vcpu": 1,
    }
    domu = _parse_domu(raw)

    assert domu.vcpu == 1
    assert domu.mmu_type == MMU_TYPE_DEFAULT
    assert domu.bootargs == DOMU_BOOTARGS_DEFAULT
    # fdt path is routed through FDT.from_file (.dtb), stub appends suffix.
    assert domu.fdt.path.endswith(".dtb")
    assert domu.fdt.addr == 0x9A000000


def test_parse_domu_honours_explicit_overrides(make_file):
    raw = {
        "kernel": {"path": make_file("Image.gz"), "addr": 0},
        "initrd": {"path": make_file("initrd.img"), "addr": 0},
        "fdt": {"path": make_file("domu1.dts"), "addr": 0},
        "vcpu": 2,
        "mmu_type": "sv39",
        "bootargs": "console=ttyS0",
    }
    domu = _parse_domu(raw)
    assert domu.mmu_type == "sv39"
    assert domu.bootargs == "console=ttyS0"


# ---- Config.from_yaml ----

def _write_yaml(tmp_path, binaries, make_file):
    doc = {
        "binaries": binaries,
        "tests": {
            "case-a": {
                "pcpu": 1,
                "memory": 2048,
                "timeout": 90,
                "interrupt_controller": "aplic-imsic",
                "xen_bootargs": "com1=poll sched=null",
                "domus": [{
                    "kernel": {"path": make_file("Image.gz"),
                               "addr": "0x808ef000"},
                    "initrd": {"path": make_file("initrd.img"),
                               "addr": "0x90400000"},
                    "fdt": {"path": make_file("domu1.dts"),
                            "addr": "0x9a000000"},
                    "vcpu": 1,
                }],
            },
        },
    }
    path = tmp_path / "config.yaml"
    path.write_text(yaml.safe_dump(doc))
    return str(path)


def test_from_yaml_builds_testconfig(tmp_path, binaries, make_file):
    path = _write_yaml(tmp_path, binaries, make_file)

    cfg = Config.from_yaml(path)

    assert set(cfg.tests) == {"case-a"}
    tc = cfg.tests["case-a"]
    assert tc.name == "case-a"
    assert tc.pcpu == 1
    assert tc.memory == 2048
    assert tc.timeout == 90
    assert tc.interrupt_controller == "aplic-imsic"
    assert tc.xen_bootargs == "com1=poll sched=null"
    assert tc.binaries.qemu == binaries["qemu"]
    assert len(tc.domus) == 1
    assert tc.host_fdt is None  # built later, not parsed from YAML


def test_from_yaml_applies_optional_defaults(tmp_path, binaries, make_file):
    doc = {
        "binaries": binaries,
        "tests": {
            "bare": {
                "pcpu": 1,
                "memory": 1024,
                "timeout": 60,
                "domus": [{
                    "kernel": {"path": make_file("Image.gz"), "addr": 0},
                    "initrd": {"path": make_file("initrd.img"), "addr": 0},
                    "fdt": {"path": make_file("domu1.dts"), "addr": 0},
                    "vcpu": 1,
                }],
            },
        },
    }
    path = tmp_path / "c.yaml"
    path.write_text(yaml.safe_dump(doc))

    tc = Config.from_yaml(path).tests["bare"]

    assert tc.interrupt_controller == config.INTERRUPT_CONTROLLER_DEFAULT
    assert tc.xen_bootargs == config.XEN_BOOTARGS_DEFAULT
    assert tc.mirror_console == config.MIRROR_CONSOLE_DEFAULT


def test_from_yaml_missing_binary_raises(tmp_path, binaries, make_file):
    binaries["qemu"] = str(tmp_path / "gone")
    path = _write_yaml(tmp_path, binaries, make_file)
    with pytest.raises(FileNotFoundError, match="BinariesConfig.qemu"):
        Config.from_yaml(path)
