# SPDX-License-Identifier: GPL-2.0-only
"""YAML config parser for qtb-based Xen riscv64 tests.

Parsing is pure: it reads the YAML into dataclasses and validates the
shared binary paths exist. Device trees are *not* compiled here; the
per-DomU `fdt` path stays as its .dts source and is turned into a .dtb
at build time (see host_dtb.build_device_trees), so loading a config
never shells out to dtc.
"""

from __future__ import annotations

from dataclasses import dataclass, field
from pathlib import Path
from typing import Dict, List, Optional

import yaml

from blob import Blob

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
    __test__ = False # not a pytest test class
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


def _parse_blob(raw: dict) -> Blob:
    return Blob(path=raw["path"], addr=int(str(raw["addr"]), 0))


def _parse_domu(raw: dict) -> DomuConfig:
    return DomuConfig(
        kernel=_parse_blob(raw["kernel"]),
        initrd=_parse_blob(raw["initrd"]),
        fdt=_parse_blob(raw["fdt"]),
        vcpu=raw["vcpu"],
        mmu_type=raw.get("mmu_type", MMU_TYPE_DEFAULT),
        bootargs=raw.get("bootargs", DOMU_BOOTARGS_DEFAULT),
    )


@dataclass
class Config:
    tests: Dict[str, TestConfig]

    @classmethod
    def from_yaml(cls, path: str) -> Config:
        with open(path) as f:
            raw = yaml.safe_load(f)

        binaries = BinariesConfig(**raw["binaries"])

        tests: Dict[str, TestConfig] = {}
        for name, tc in raw.get("tests", {}).items():
            tests[name] = TestConfig(
                name=name,
                pcpu=tc["pcpu"],
                memory=tc["memory"],
                binaries=binaries,
                domus=[_parse_domu(d) for d in tc["domus"]],
                timeout=tc.get("timeout", TIMEOUT_DEFAULT),
                interrupt_controller=tc.get(
                    "interrupt_controller", INTERRUPT_CONTROLLER_DEFAULT
                ),
                mmu_type=tc.get("mmu_type", XEN_MMU_TYPE_DEFAULT),
                xen_bootargs=tc.get("xen_bootargs", XEN_BOOTARGS_DEFAULT),
            )

        return cls(tests=tests)
