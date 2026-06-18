# SPDX-License-Identifier: GPL-2.0-only
"""YAML config parser for qtb-based Xen riscv64 tests.

Parsing is pure: it reads the YAML into dataclasses and validates the
shared binary paths exist. Device trees are *not* compiled here; the
per-DomU `fdt` path stays as its .dts source and is turned into a .dtb
at build time (see host_dtb.build_device_trees), so loading a config
never shells out to dtc.
"""

from __future__ import annotations

import functools
import inspect
from dataclasses import dataclass
from pathlib import Path

import yaml

from paths import resolve_binary, resolve_path
from blob import Blob

MMU_TYPE_DEFAULT: str = "sv48"
XEN_MMU_TYPE_DEFAULT: str = MMU_TYPE_DEFAULT
INTERRUPT_CONTROLLER_DEFAULT: str = "aplic-imsic"
XEN_BOOTARGS_DEFAULT: str = ""
DOMU_BOOTARGS_DEFAULT: str = "rw root=/dev/ram"
TIMEOUT_DEFAULT: int = 120


def required_keys(argument_name: str, keys: set, label: str = ""):
    """Validate the dict passed as `argument_name` has every key in `keys` before the wrapped parser runs."""
    keys = set(keys)

    def decorate(func):
        sig = inspect.signature(func)

        @functools.wraps(func)
        def wrapper(*args, **kwargs):
            arg = sig.bind(*args, **kwargs).arguments[argument_name]
            missing = keys - arg.keys()
            if missing:
                raise ValueError(
                    f"{label or func.__name__} missing keys: {sorted(missing)}"
                )
            return func(*args, **kwargs)

        return wrapper

    return decorate


@dataclass
class BinariesConfig:
    qemu: Path
    firmware: Path
    xen: Path


@dataclass
class DomuConfig:
    kernel: Blob
    initrd: Blob
    fdt: Blob
    vcpu: int
    bootargs: str
    mmu_type: str


def _parse_blob(raw: dict) -> Blob:
    """Source path (e.g. fdt .dts): resolved against the config dir."""
    return Blob(path=resolve_path(raw["path"]), addr=int(str(raw["addr"]), 0))


def _parse_artifact(raw: dict) -> Blob:
    """Build artifact (kernel/initrd): resolved against $QTB_BINARIES_DIR."""
    return Blob(path=resolve_binary(raw["path"]), addr=int(str(raw["addr"]), 0))


@required_keys("raw", {"kernel", "initrd", "fdt", "vcpu"}, label="domU config")
def _parse_domu(raw: dict) -> DomuConfig:
    return DomuConfig(
        kernel=_parse_artifact(raw["kernel"]),
        initrd=_parse_artifact(raw["initrd"]),
        fdt=_parse_blob(raw["fdt"]),
        vcpu=raw["vcpu"],
        mmu_type=raw.get("mmu_type", MMU_TYPE_DEFAULT),
        bootargs=raw.get("bootargs", DOMU_BOOTARGS_DEFAULT),
    )


@required_keys("raw", {"qemu", "firmware", "xen"}, label="binaries config")
def _parse_binaries(raw: dict) -> BinariesConfig:
    return BinariesConfig(
        qemu=resolve_binary(raw["qemu"]),
        firmware=resolve_binary(raw["firmware"]),
        xen=resolve_binary(raw["xen"]),
    )


@required_keys("raw", {"pcpu", "memory"}, label="machine config")
def _parse_machine(raw: dict, binaries: BinariesConfig, machine: str) -> MachineConfig:
    return MachineConfig(
        name=machine,
        pcpu=raw["pcpu"],
        memory=raw["memory"],
        binaries=binaries,
        domus=[_parse_domu(d) for d in raw["domus"]],
        timeout=raw.get("timeout", TIMEOUT_DEFAULT),
        interrupt_controller=raw.get(
            "interrupt_controller", INTERRUPT_CONTROLLER_DEFAULT
        ),
        mmu_type=raw.get("mmu_type", XEN_MMU_TYPE_DEFAULT),
        xen_bootargs=raw.get("xen_bootargs", XEN_BOOTARGS_DEFAULT),
    )


@dataclass
class MachineConfig:
    """One named machine: the test-agnostic description of what to boot.

    A machine is reusable across test types; a test (see RiscvQtbTest
    subclasses) picks a machine by name and layers its own parameters on top.
    """

    name: str
    pcpu: int
    memory: int  # MB
    domus: list[DomuConfig]
    binaries: BinariesConfig
    interrupt_controller: str
    mmu_type: str  # Xen (host) MMU type, injected into the host dts cpus.
    xen_bootargs: str
    timeout: int

    @classmethod
    def from_config(cls, file_name: str, machine: str) -> MachineConfig:
        parsers = {
            ".yaml": cls._from_yaml,
            ".yml": cls._from_yaml,
            ".json": cls._from_json,
        }
        ext = Path(file_name).suffix.lower()
        parser = parsers.get(ext)
        if parser is None:
            raise ValueError(f"unsupported config format {ext!r} for {file_name!r}")

        return parser(file_name, machine)

    @classmethod
    def _from_json(cls, file_name: str, machine: str) -> MachineConfig:
        raise NotImplementedError(f"{cls.__name__} has no JSON parser")

    @classmethod
    def _from_yaml(cls, file_name: str, machine: str) -> MachineConfig:
        """Build only the single named machine from the catalog at `path`.

        A test run boots one machine, so there is no need to construct the
        whole catalog: parse the YAML, validate the shared binaries, and
        build just the requested entry.
        """
        fpath: Path = resolve_path(file_name)
        raw: dict = yaml.safe_load(fpath.read_text())

        required = ("binaries", "machines")
        missing = [k for k in required if k not in raw]
        if missing:
            raise ValueError(f"Global config config missing keys: {missing}")

        machines = raw["machines"]
        if machine not in machines:
            known = ", ".join(sorted(machines)) or "(none)"
            raise ValueError(f"unknown machine {machine!r}; known machines: {known}")

        binaries: BinariesConfig = _parse_binaries(raw["binaries"])
        machine_cfg: MachineConfig = _parse_machine(
            machines[machine], binaries, machine
        )

        return machine_cfg
