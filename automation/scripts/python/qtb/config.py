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
MIRROR_CONSOLE_DEFAULT: bool = True
TIMEOUT_DEFAULT: int = 120

# Host-side fakedev-irq injection defaults, taken from the host
# platform tree (dts/host-*.dts): fakedev-irq@e000000 is wired to the
# S-mode APLIC on input lines 15 and 16 (interrupts = <0x0f 4 0x10 4>).
# Pulsing these over qtest is the host equivalent of the guest's
# `echo 1 > .../trigg` in rcS_aia. The APLIC's QOM path is discovered at
# runtime (RiscvTestMachine._resolve_aplic_s_path).
AIA_IRQS_DEFAULT: List[int] = [15, 16]


@dataclass
class AiaInjectConfig:
    """How to drive fakedev-irq input lines from the host over qtest."""

    aia_irqs: List[int] = field(default_factory=lambda: list(AIA_IRQS_DEFAULT))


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
    name: str
    pcpu: int
    memory: int  # MB
    domus: List[DomuConfig]
    binaries: BinariesConfig
    interrupt_controller: str
    mmu_type: str  # Xen (host) MMU type, injected into the host dts cpus.
    xen_bootargs: str
    mirror_console: bool
    timeout: int
    # When set, the runner pulses the fakedev-irq lines from the host
    # over qtest instead of letting the guest write its trigg sysfs file.
    aia_inject: Optional[AiaInjectConfig] = None
    # Compiled Xen host device tree (-dtb), set by build_device_trees();
    # not parsed from YAML.
    host_fdt: Optional[str] = None


def _parse_blob(raw: dict) -> Blob:
    return Blob(path=raw["path"], addr=int(str(raw["addr"]), 0))


def _parse_aia_inject(raw: Optional[dict]) -> Optional[AiaInjectConfig]:
    if raw is None:
        return None
    return AiaInjectConfig(
        aia_irqs=[int(str(i), 0) for i in raw.get("aia_irqs", AIA_IRQS_DEFAULT)],
    )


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
                mirror_console=tc.get("mirror_console", MIRROR_CONSOLE_DEFAULT),
                interrupt_controller=tc.get(
                    "interrupt_controller", INTERRUPT_CONTROLLER_DEFAULT
                ),
                mmu_type=tc.get("mmu_type", XEN_MMU_TYPE_DEFAULT),
                xen_bootargs=tc.get("xen_bootargs", XEN_BOOTARGS_DEFAULT),
                aia_inject=_parse_aia_inject(tc.get("aia_inject")),
            )

        return cls(tests=tests)
