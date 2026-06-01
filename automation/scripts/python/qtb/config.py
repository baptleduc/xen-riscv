# SPDX-License-Identifier: GPL-2.0-only
"""YAML config parser for qtb-based Xen riscv64 tests."""

from __future__ import annotations

from pathlib import Path
import subprocess
import yaml
from dataclasses import dataclass, field
from typing import Dict, List, Optional

DTB_OUT_DIR = "./binaries"


@dataclass
class Blob:
    """A loadable binary blob: a path and its guest physical load address."""

    path: str
    addr: int


def _parse_blob(raw: dict) -> Blob:
    return Blob(path=raw["path"], addr=int(str(raw["addr"]), 0))


@dataclass
class FDT(Blob):
    """A guest device tree: a .dts source or prebuilt .dtb plus load addr.

    On construction the .dts source is compiled to a .dtb under
    DTB_OUT_DIR (a prebuilt .dtb passes through unchanged). The
    resulting loadable blob path is available as `dtb`.
    """

    # Compiled .dtb path, derived from `path` in __post_init__.
    dtb: str = field(init=False)

    def __post_init__(self) -> None:
        self.dtb = self._compile_dtb(self.path)

    @staticmethod
    def _compile_dtb(dts_path: str, out_dir: str = DTB_OUT_DIR) -> str:
        """Compile a .dts source to a .dtb under out_dir; pass blobs through."""
        dts = Path(dts_path)
        if not dts.exists():
            raise FileNotFoundError(
                f"Device tree {str(dts)!r} not found "
                "(expected a .dts source or prebuilt .dtb)"
            )
        if dts.suffix == ".dtb":  # already a blob, nothing to compile
            return dts_path
        out = Path(out_dir)
        out.mkdir(parents=True, exist_ok=True)
        dtb = out / (dts.stem + ".dtb")
        try:
            subprocess.run(
                ["dtc", "-I", "dts", "-O", "dtb", "-o", str(dtb), str(dts)],
                check=True,
                capture_output=True,
                text=True,
            )
        except FileNotFoundError as e:
            raise RuntimeError(
                "dtc not found in PATH; install device-tree-compiler"
            ) from e
        except subprocess.CalledProcessError as e:
            raise RuntimeError(
                f"dtc failed on {str(dts)!r} (exit {e.returncode}):\n{e.stderr}"
            ) from e
        return str(dtb)


@dataclass
class DomuConfig:
    kernel: Blob
    initrd: Blob
    fdt: FDT
    vcpu: int
    bootargs: str
    mmu_type: Optional[str] = None


@dataclass
class TestConfig:
    name: str
    pcpu: int
    memory: int  # MB
    domus: List[DomuConfig]
    binaries: BinariesConfig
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
        for name, path in [
            ("qemu", self.qemu),
            ("firmware", self.firmware),
            ("xen", self.xen),
        ]:
            if not Path(path).exists():
                raise FileNotFoundError(f"BinariesConfig.{name}: {path!r} not found")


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


def _parse_domu(raw: dict) -> DomuConfig:
    fdt_raw = raw["fdt"]
    return DomuConfig(
        kernel=_parse_blob(raw["kernel"]),
        initrd=_parse_blob(raw["initrd"]),
        fdt=FDT(path=fdt_raw["path"], addr=int(str(fdt_raw["addr"]), 0)),
        vcpu=raw["vcpu"],
        mmu_type=raw.get("mmu_type"),
        bootargs=raw.get("bootargs", ""),
    )
