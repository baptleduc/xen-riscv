# SPDX-License-Identifier: GPL-2.0-only
"""YAML config parser for qtb-based Xen riscv64 tests.

Parsing is pure: it reads the YAML into dataclasses and validates the
shared binary paths exist. Device trees are *not* compiled here; the
per-DomU `fdt` path stays as its .dts source and is turned into a .dtb
at build time (see host_dtb.build_device_trees), so loading a config
never shells out to dtc.
"""

from __future__ import annotations

import os
from dataclasses import dataclass, field
from pathlib import Path
from typing import Dict, List, Optional

import yaml

from blob import Blob

# Env var overriding where the build artifacts (qemu/firmware/xen/kernel/
# initrd) live. When unset, they default to a `binaries/` dir next to the
# config file. Source files (the DomU .dts) are always resolved relative
# to the config file itself.
BINARIES_DIR_ENV: str = "QTB_BINARIES_DIR"

MMU_TYPE_DEFAULT: str = "sv48"
XEN_MMU_TYPE_DEFAULT: str = MMU_TYPE_DEFAULT
INTERRUPT_CONTROLLER_DEFAULT: str = "aplic-imsic"
XEN_BOOTARGS_DEFAULT: str = ""
DOMU_BOOTARGS_DEFAULT: str = "rw root=/dev/ram"
TIMEOUT_DEFAULT: int = 120


@dataclass
class BinariesConfig:
    qemu: str
    firmware: str
    xen: str

    def __post_init__(self) -> None:
        for name, path in [
            ("qemu", self.qemu),
            ("firmware", self.firmware),
            ("xen", self.xen),
        ]:
            if not Path(path).exists():
                raise FileNotFoundError(f"BinariesConfig.{name}: {path!r} not found")


@dataclass
class DomuConfig:
    kernel: Blob
    initrd: Blob
    # Partial device tree, loaded as a module. `fdt.path` is the .dts
    # source until build_device_trees() compiles it to a .dtb in place.
    fdt: Blob
    vcpu: int
    bootargs: str
    mmu_type: str


@dataclass
class TestConfig:
    __test__ = False  # not a pytest test class
    name: str
    pcpu: int
    memory: int  # MB
    domus: List[DomuConfig]
    binaries: BinariesConfig
    interrupt_controller: str
    mmu_type: str  # Xen (host) MMU type, injected into the host dts cpus.
    xen_bootargs: str
    timeout: int
    # When set, the runner pulses the fakedev-irq lines from the host
    # over qtest instead of letting the guest write its trigg sysfs file.
    aia_irqs: Optional[tuple[int, ...]] = None
    # Compiled Xen host device tree (-dtb), set by build_device_trees();
    # not parsed from YAML.
    host_fdt: Optional[str] = None


def _resolve(base: Path, path: str) -> str:
    """Resolve `path` against `base`, leaving absolute paths untouched."""
    p = Path(path)
    return str(p if p.is_absolute() else base / p)


def _parse_blob(raw: dict, base: Path = Path(".")) -> Blob:
    return Blob(path=_resolve(base, raw["path"]), addr=int(str(raw["addr"]), 0))


def _parse_domu(
    raw: dict, bin_dir: Path = Path("."), src_dir: Path = Path(".")
) -> DomuConfig:
    return DomuConfig(
        # kernel/initrd are build artifacts -> bin_dir; fdt is checked-in
        # .dts source living next to the config -> src_dir.
        kernel=_parse_blob(raw["kernel"], bin_dir),
        initrd=_parse_blob(raw["initrd"], bin_dir),
        fdt=_parse_blob(raw["fdt"], src_dir),
        vcpu=raw["vcpu"],
        mmu_type=raw.get("mmu_type", MMU_TYPE_DEFAULT),
        bootargs=raw.get("bootargs", DOMU_BOOTARGS_DEFAULT),
    )


@dataclass
class Config:
    tests: Dict[str, TestConfig]

    @classmethod
    def from_yaml(cls, path: str, binaries_dir: Optional[str] = None) -> Config:
        cfg_dir = Path(path).resolve().parent
        # Source (.dts) is resolved relative to the config file; artifacts
        # default to `binaries/` next to it. Artifact-dir precedence:
        # `binaries_dir` arg (CLI) > $QTB_BINARIES_DIR > cfg_dir/binaries.
        src_dir = cfg_dir
        bin_dir = Path(
            binaries_dir
            or os.environ.get(BINARIES_DIR_ENV, str(cfg_dir / "binaries"))
        )

        with open(path) as f:
            raw = yaml.safe_load(f)

        b = raw["binaries"]
        binaries = BinariesConfig(
            qemu=_resolve(bin_dir, b["qemu"]),
            firmware=_resolve(bin_dir, b["firmware"]),
            xen=_resolve(bin_dir, b["xen"]),
        )

        tests: Dict[str, TestConfig] = {}
        for name, tc in raw.get("tests", {}).items():
            tests[name] = TestConfig(
                name=name,
                pcpu=tc["pcpu"],
                memory=tc["memory"],
                binaries=binaries,
                domus=[_parse_domu(d, bin_dir, src_dir) for d in tc["domus"]],
                timeout=tc.get("timeout", TIMEOUT_DEFAULT),
                interrupt_controller=tc.get(
                    "interrupt_controller", INTERRUPT_CONTROLLER_DEFAULT
                ),
                mmu_type=tc.get("mmu_type", XEN_MMU_TYPE_DEFAULT),
                xen_bootargs=tc.get("xen_bootargs", XEN_BOOTARGS_DEFAULT),
            )

        return cls(tests=tests)
