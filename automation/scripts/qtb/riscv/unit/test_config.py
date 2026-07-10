# SPDX-License-Identifier: GPL-2.0-only
"""Unit tests for the YAML machine-catalog parser."""

from __future__ import annotations

from pathlib import Path

import pytest
import yaml

from config import (
    DOMU_BOOTARGS_DEFAULT,
    MMU_TYPE_DEFAULT,
    XEN_BOOTARGS_DEFAULT,
    XEN_MMU_TYPE_DEFAULT,
    MachineConfig,
    _dt_params,
    _parse_binaries,
    _parse_domu,
)
from conftest import CATALOG, RAW_DEVICES


@pytest.fixture
def binaries(make_file):
    """Raw binaries dict pointing at three existing files."""
    return {
        "qemu": make_file("qemu-system-riscv64"),
        "firmware": make_file("fw.bin"),
        "xen": make_file("xen"),
    }


# ---- _dt_params ----


def test_dt_params_parses_addr_and_devices():
    addr, devices = _dt_params(
        {"addr": "0x9a000000", "devices": ["fakedev0", "uart1"]}, CATALOG
    )
    assert addr == 0x9A000000
    assert devices == [CATALOG["fakedev0"], CATALOG["uart1"]]


def test_dt_params_decimal_and_int_addresses():
    assert _dt_params({"addr": "256", "devices": ["uart1"]}, CATALOG)[0] == 256
    assert _dt_params({"addr": 256, "devices": ["uart1"]}, CATALOG)[0] == 256


def test_dt_params_missing_key_raises():
    with pytest.raises(ValueError, match="missing keys"):
        _dt_params({"addr": 0}, CATALOG)  # devices missing


def test_dt_params_unknown_device_raises():
    with pytest.raises(ValueError, match="doesn't exist"):
        _dt_params({"addr": 0, "devices": ["fakdev0"]}, CATALOG)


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
        "dt": {"addr": "0x9a000000", "devices": ["fakedev0", "uart1"]},
        "vcpu": 1,
    }
    domu = _parse_domu(raw, index=1, available_devices=CATALOG)

    assert domu.vcpu == 1
    assert domu.kernel.path.name == "Image.gz"
    assert domu.kernel.addr == 0x808EF000
    assert domu.initrd.path.name == "initrd.img"
    assert domu.initrd.addr == 0x90400000
    assert domu.mmu_type == MMU_TYPE_DEFAULT
    assert domu.bootargs == DOMU_BOOTARGS_DEFAULT
    assert domu.dt.dts.suffix == ".dts"  # rendered DomU tree
    assert domu.dt.addr == 0x9A000000
    text = domu.dt.dts.read_text()
    assert "fakedev-irq@e000000" in text  # rendered from the device catalog
    assert "serial@11001000" in text


def test_parse_domu_missing_key_raises(make_file):
    raw = {
        "kernel": {"path": make_file("Image.gz"), "addr": 0},
        "initrd": {"path": make_file("initrd.img"), "addr": 0},
        # dt missing
        "vcpu": 1,
    }
    with pytest.raises(ValueError, match="missing keys"):
        _parse_domu(raw, index=1, available_devices=CATALOG)


def test_parse_domu_honours_explicit_overrides(make_file):
    raw = {
        "kernel": {"path": make_file("Image.gz"), "addr": 0},
        "initrd": {"path": make_file("initrd.img"), "addr": 0},
        "dt": {"addr": 0, "devices": ["fakedev0", "uart1"]},
        "vcpu": 2,
        "mmu_type": "sv39",
        "bootargs": "console=ttyS0",
    }
    domu = _parse_domu(raw, index=1, available_devices=CATALOG)
    assert domu.mmu_type == "sv39"
    assert domu.bootargs == "console=ttyS0"


# ---- MachineConfig.from_config ----


def _write_yaml(tmp_path, binaries, make_file, name="machine-a", **machine_overrides):
    machine = {
        "pcpu": 1,
        "memory": 2048,
        "timeout": 90,
        "interrupt_controller": "aplic-imsic",
        "aia_guests": 7,
        "xen_bootargs": "com1=poll sched=null",
        "domus": [
            {
                "kernel": {"path": make_file("Image.gz"), "addr": "0x808ef000"},
                "initrd": {"path": make_file("initrd.img"), "addr": "0x90400000"},
                "dt": {"addr": "0x9a000000", "devices": ["fakedev0", "uart1"]},
                "vcpu": 1,
            }
        ],
    }
    machine.update(machine_overrides)
    doc = {"binaries": binaries, "devices": RAW_DEVICES, "machines": {name: machine}}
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
        mmu_type=None,
        xen_bootargs=None,
    )
    # Drop the keys set to None so the parser sees them as absent.
    doc = yaml.safe_load(Path(path).read_text())
    for k in ("mmu_type", "xen_bootargs"):
        doc["machines"]["bare"].pop(k, None)
    Path(path).write_text(yaml.safe_dump(doc))

    mc = MachineConfig.from_config(path, "bare")

    assert mc.mmu_type == XEN_MMU_TYPE_DEFAULT
    assert mc.xen_bootargs == XEN_BOOTARGS_DEFAULT


def test_from_config_missing_interrupt_controller_raises(tmp_path, binaries, make_file):
    path = _write_yaml(tmp_path, binaries, make_file, name="bare")
    doc = yaml.safe_load(Path(path).read_text())
    del doc["machines"]["bare"]["interrupt_controller"]
    Path(path).write_text(yaml.safe_dump(doc))

    with pytest.raises(ValueError, match="interrupt_controller"):
        MachineConfig.from_config(path, "bare")


def test_from_config_unknown_interrupt_controller_raises(tmp_path, binaries, make_file):
    path = _write_yaml(tmp_path, binaries, make_file, interrupt_controller="bogus")
    with pytest.raises(ValueError, match="unknown interrupt_controller"):
        MachineConfig.from_config(path, "machine-a")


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
