# SPDX-License-Identifier: GPL-2.0-only
"""YAML config parser for qtb-based Xen riscv64 tests."""

from __future__ import annotations

from pathlib import Path
import yaml
from dataclasses import dataclass
from typing import Dict, List, Optional


@dataclass
class DomuConfig:
    kernel: Blob
    initrd: Blob
    vcpu: int
    bootargs: str
    dts: Optional[Blob] = None
    mmu_type: Optional[str] = None


@dataclass
class TestConfig:
    name: str
    pcpu: int
    memory: int  # MB
    domus: List[DomuConfig]
    binaries: BinariesConfig
    dtb_path: str
    interrupt_controller: str = "aplic-imsic"
    xen_bootargs: str = ""
    mirror_console: bool = False
    timeout: int = 120


@dataclass
class BinariesConfig:
    qemu: str
    firmware: str
    xen: str

    def __post_init__(self) -> None:
        for field, path in [
            ("qemu", self.qemu),
            ("firmware", self.firmware),
            ("xen", self.xen),
        ]:
            if not Path(path).exists():
                raise FileNotFoundError(f"BinariesConfig.{field}: {path!r} not found")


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
            domus = [_parse_domu(d) for d in tc["domus"]]
            tests[name] = TestConfig(
                name=name,
                pcpu=tc["pcpu"],
                memory=tc["memory"],
                mirror_console=tc["mirror_console"],
                timeout=tc["timeout"],
                binaries=binaries,
                domus=domus,
                interrupt_controller=tc.get("interrupt_controller", "aplic-imsic"),
                xen_bootargs=tc.get("xen_bootargs", ""),
            )

        return cls(tests=tests)


@dataclass
class Blob:
    """A loadable binary blob: a path and its guest physical load address."""

    path: str
    addr: int


def _parse_blob(raw: dict) -> Blob:
    return Blob(path=raw["path"], addr=int(str(raw["addr"]), 0))


def _parse_domu(raw: dict) -> DomuConfig:
    fdt_raw = raw.get("fdt")
    return DomuConfig(
        kernel=_parse_blob(raw["kernel"]),
        initrd=_parse_blob(raw["initrd"]),
        fdt=_parse_blob(fdt_raw) if fdt_raw else None,
        vcpu=raw["vcpu"],
        mmu_type=raw.get("mmu_type"),
        bootargs=raw.get("bootargs", ""),
    )
