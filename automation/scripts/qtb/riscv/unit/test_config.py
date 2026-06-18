# SPDX-License-Identifier: GPL-2.0-only
"""Unit tests for the YAML machine-catalog parser."""

from __future__ import annotations

from pathlib import Path

import pytest
import yaml

from config import (
    DOMU_BOOTARGS_DEFAULT,
    INTERRUPT_CONTROLLER_DEFAULT,
    MMU_TYPE_DEFAULT,
    XEN_BOOTARGS_DEFAULT,
    XEN_MMU_TYPE_DEFAULT,
    MachineConfig,
    _parse_binaries,
    _parse_blob,
    _parse_domu,
)


@pytest.fixture
def binaries(make_file):
    """Raw binaries dict pointing at three existing files."""
    return {
        "qemu": make_file("qemu-system-riscv64"),
        "firmware": make_file("fw.bin"),
        "xen": make_file("xen"),
    }


# ---- _parse_blob ----


def test_parse_blob_hex_address(make_file):
    k = make_file("k")
    b = _parse_blob({"path": k, "addr": "0x808ef000"})
    assert b.path == Path(k)
    assert b.addr == 0x808EF000


def test_parse_blob_decimal_and_int_addresses(make_file):
    k = make_file("k")
    assert _parse_blob({"path": k, "addr": "256"}).addr == 256
    assert _parse_blob({"path": k, "addr": 256}).addr == 256


def test_parse_blob_missing_path_raises(tmp_path):
    with pytest.raises(FileNotFoundError):
        _parse_blob({"path": str(tmp_path / "absent"), "addr": 0})


# ---- _parse_binaries ----


def test_parse_binaries_resolves_existing_paths(binaries):
    cfg = _parse_binaries(binaries)
    assert cfg.qemu == Path(binaries["qemu"])
    assert cfg.firmware == Path(binaries["firmware"])
    assert cfg.xen == Path(binaries["xen"])


def test_parse_binaries_missing_key_raises(binaries):
    del binaries["xen"]
    with pytest.raises(ValueError, match="missing keys"):
        _parse_binaries(binaries)


def test_parse_binaries_missing_file_raises(binaries, tmp_path):
    binaries["xen"] = str(tmp_path / "absent")
    with pytest.raises(FileNotFoundError):
        _parse_binaries(binaries)


# ---- _parse_domu ----


def test_parse_domu_applies_defaults(make_file):
    raw = {
        "kernel": {"path": make_file("Image.gz"), "addr": "0x808ef000"},
        "initrd": {"path": make_file("initrd.img"), "addr": "0x90400000"},
        "fdt": {"path": make_file("domu-fakedev0-uart0.dts"), "addr": "0x9a000000"},
        "vcpu": 1,
    }
    domu = _parse_domu(raw)

    assert domu.vcpu == 1
    assert domu.kernel.path.name == "Image.gz"
    assert domu.kernel.addr == 0x808EF000
    assert domu.initrd.path.name == "initrd.img"
    assert domu.initrd.addr == 0x90400000
    assert domu.mmu_type == MMU_TYPE_DEFAULT
    assert domu.bootargs == DOMU_BOOTARGS_DEFAULT
    assert domu.fdt.path.suffix == ".dts"
    assert domu.fdt.addr == 0x9A000000


def test_parse_domu_missing_key_raises(make_file):
    raw = {
        "kernel": {"path": make_file("Image.gz"), "addr": 0},
        "initrd": {"path": make_file("initrd.img"), "addr": 0},
        # fdt missing
        "vcpu": 1,
    }
    with pytest.raises(ValueError, match="missing keys"):
        _parse_domu(raw)


def test_parse_domu_honours_explicit_overrides(make_file):
    raw = {
        "kernel": {"path": make_file("Image.gz"), "addr": 0},
        "initrd": {"path": make_file("initrd.img"), "addr": 0},
        "fdt": {"path": make_file("domu-fakedev0-uart0.dts"), "addr": 0},
        "vcpu": 2,
        "mmu_type": "sv39",
        "bootargs": "console=ttyS0",
    }
    domu = _parse_domu(raw)
    assert domu.mmu_type == "sv39"
    assert domu.bootargs == "console=ttyS0"


# ---- MachineConfig.from_config ----


def _write_yaml(tmp_path, binaries, make_file, name="machine-a", **machine_overrides):
    machine = {
        "pcpu": 1,
        "memory": 2048,
        "timeout": 90,
        "interrupt_controller": "aplic-imsic",
        "xen_bootargs": "com1=poll sched=null",
        "domus": [
            {
                "kernel": {"path": make_file("Image.gz"), "addr": "0x808ef000"},
                "initrd": {"path": make_file("initrd.img"), "addr": "0x90400000"},
                "fdt": {"path": make_file("domu-fakedev0-uart0.dts"), "addr": "0x9a000000"},
                "vcpu": 1,
            }
        ],
    }
    machine.update(machine_overrides)
    doc = {"binaries": binaries, "machines": {name: machine}}
    path = tmp_path / "config.yaml"
    path.write_text(yaml.safe_dump(doc))
    return str(path)


def test_from_config_builds_machineconfig(tmp_path, binaries, make_file):
    path = _write_yaml(tmp_path, binaries, make_file)

    mc = MachineConfig.from_config(path, "machine-a")

    assert mc.name == "machine-a"
    assert mc.pcpu == 1
    assert mc.memory == 2048
    assert mc.timeout == 90
    assert mc.interrupt_controller == "aplic-imsic"
    assert mc.xen_bootargs == "com1=poll sched=null"
    assert mc.binaries.qemu == Path(binaries["qemu"])
    assert len(mc.domus) == 1


def test_from_config_applies_optional_defaults(tmp_path, binaries, make_file):
    # A machine with only the required keys falls back to the module defaults.
    path = _write_yaml(
        tmp_path,
        binaries,
        make_file,
        name="bare",
        interrupt_controller=None,
        mmu_type=None,
        xen_bootargs=None,
    )
    # Drop the keys set to None so the parser sees them as absent.
    doc = yaml.safe_load(Path(path).read_text())
    for k in ("interrupt_controller", "mmu_type", "xen_bootargs"):
        doc["machines"]["bare"].pop(k, None)
    Path(path).write_text(yaml.safe_dump(doc))

    mc = MachineConfig.from_config(path, "bare")

    assert mc.interrupt_controller == INTERRUPT_CONTROLLER_DEFAULT
    assert mc.mmu_type == XEN_MMU_TYPE_DEFAULT
    assert mc.xen_bootargs == XEN_BOOTARGS_DEFAULT


def test_from_config_unknown_machine_raises(tmp_path, binaries, make_file):
    path = _write_yaml(tmp_path, binaries, make_file)
    with pytest.raises(ValueError, match="unknown machine 'nope'"):
        MachineConfig.from_config(path, "nope")


def test_from_config_missing_binary_raises(tmp_path, binaries, make_file):
    binaries["qemu"] = str(tmp_path / "gone")
    path = _write_yaml(tmp_path, binaries, make_file)
    with pytest.raises(FileNotFoundError):
        MachineConfig.from_config(path, "machine-a")


def test_from_config_rejects_unknown_format(tmp_path):
    bogus = tmp_path / "config.toml"
    bogus.write_text("")
    with pytest.raises(ValueError, match="unsupported config format"):
        MachineConfig.from_config(str(bogus), "machine-a")
