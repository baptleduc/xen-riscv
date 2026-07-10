# SPDX-License-Identifier: GPL-2.0-only
"""YAML config parser for qtb-based Xen riscv64 tests.

Parsing steps:
    - validate the YAML
    - build the dataclasses: each DomU declares its passthrough `devices`,
      a `fdt` load address, and the partial device tree is rendered and stored
      in the DomU class
"""

from __future__ import annotations

import functools
import inspect
from dataclasses import dataclass, InitVar
from pathlib import Path
from typing import Any

import yaml

from paths import resolve_binary, resolve_path
from blob import Blob
from xen_dt import build_domu_partial_device_tree, build_xen_device_tree

MMU_TYPE_DEFAULT: str = "sv48"
XEN_MMU_TYPE_DEFAULT: str = MMU_TYPE_DEFAULT
XEN_BOOTARGS_DEFAULT: str = ""
DOMU_BOOTARGS_DEFAULT: str = "rw root=/dev/ram"
TIMEOUT_DEFAULT: int = 120

INTERRUPT_CONTROLLERS: set = {"aplic-imsic"}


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


@dataclass(frozen=True)
class DeviceConfig:
    """One device from the config `devices:` catalog (host DT + DomU pfdt).

    Hashable (frozen, tuple irqs) so machines/domUs hold them in a set; a
    machine's device set is the union of its domUs' device sets.
    """

    name: str
    node: str
    compatible: str
    addr: int  # MMIO base
    irqs: tuple[int, ...]
    type: int  # IRQ trigger type
    clock: int | None = None  # clock-frequency, uarts only


@dataclass(frozen=True)
class DomuConfig:
    kernel: Blob
    initrd: Blob
    vcpu: int
    bootargs: str
    mmu_type: str
    devices: list[DeviceConfig]
    addr: InitVar[int]  # domU partial device tree load address
    index: InitVar[int]  # position in the machine's domU list, for the dts filename

    def __post_init__(self, addr: int, index: int):
        super().__setattr__(
            "dt",
            build_domu_partial_device_tree(self.devices, addr, index),
        )


def _parse_addr(addr: Any) -> int:
    return int(str(addr), 0)


@required_keys(
    "raw", {"node", "compatible", "addr", "irqs", "type"}, label="device config"
)
def _parse_device(name: str, raw: dict) -> DeviceConfig:
    """Build one device from devices entry."""
    return DeviceConfig(
        name=name,
        node=raw["node"],
        compatible=raw["compatible"],
        addr=_parse_addr(raw["addr"]),
        irqs=tuple(raw["irqs"]),
        type=int(raw["type"]),
        clock=_parse_addr(raw["clock"]) if "clock" in raw else None,
    )


@required_keys("raw", {"path", "addr"}, label="artifact config")
def _parse_artifact(raw: dict) -> Blob:
    """Build artifact (kernel/initrd): resolved against $QTB_BINARIES_DIR."""
    return Blob(path=resolve_binary(raw["path"]), addr=_parse_addr(raw["addr"]))


@required_keys("raw", {"addr", "devices"}, label="domU fdt config")
def _dt_params(
    raw: dict, available_devices: dict[str, DeviceConfig]
) -> tuple[int, list[DeviceConfig]]:
    """Extract the domU partial device tree load address and passthrough device list."""
    devices: list[DeviceConfig] = []
    for d in list(raw["devices"]):
        if d not in available_devices.keys():
            raise ValueError(f"{d!r} doesn't exist in devices list")
        devices.append(available_devices[d])

    return _parse_addr(raw["addr"]), devices


@required_keys("raw", {"kernel", "initrd", "dt", "vcpu"}, label="domU config")
def _parse_domu(
    raw: dict, index: int, available_devices: dict[str, DeviceConfig]
) -> DomuConfig:
    addr, devices = _dt_params(raw["dt"], available_devices)
    return DomuConfig(
        kernel=_parse_artifact(raw["kernel"]),
        initrd=_parse_artifact(raw["initrd"]),
        vcpu=raw["vcpu"],
        mmu_type=raw.get("mmu_type", MMU_TYPE_DEFAULT),
        bootargs=raw.get("bootargs", DOMU_BOOTARGS_DEFAULT),
        addr=addr,
        devices=devices,
        index=index,
    )


@required_keys("raw", {"qemu", "firmware", "xen"}, label="binaries config")
def _parse_binaries(raw: dict) -> BinariesConfig:
    return BinariesConfig(
        qemu=resolve_binary(raw["qemu"]),
        firmware=resolve_binary(raw["firmware"]),
        xen=resolve_binary(raw["xen"]),
    )


@required_keys(
    "raw", {"pcpu", "memory", "interrupt_controller"}, label="machine config"
)
def _parse_machine(
    raw: dict,
    binaries: BinariesConfig,
    machine: str,
    available_devices: dict[str, DeviceConfig],
) -> MachineConfig:
    interrupt_controller = raw["interrupt_controller"]
    if interrupt_controller not in INTERRUPT_CONTROLLERS:
        raise ValueError(
            f"machine {machine!r}: unknown interrupt_controller "
            f"{interrupt_controller!r}; valid: {sorted(INTERRUPT_CONTROLLERS)}"
        )

    if interrupt_controller == "aplic-imsic" and "aia_guests" not in raw:
        raise ValueError(
            f"machine {machine!r}: 'aia_guests' is required for "
            "interrupt_controller 'aplic-imsic'"
        )

    return MachineConfig(
        name=machine,
        pcpu=raw["pcpu"],
        memory=raw["memory"],
        binaries=binaries,
        devices=available_devices,
        domus=[_parse_domu(d, i, available_devices) for i, d in enumerate(raw["domus"], 1)],
        interrupt_controller=interrupt_controller,
        aia_guests=raw["aia_guests"],
        timeout=raw.get("timeout", TIMEOUT_DEFAULT),
        mmu_type=raw.get("mmu_type", XEN_MMU_TYPE_DEFAULT),
        xen_bootargs=raw.get("xen_bootargs", XEN_BOOTARGS_DEFAULT),
    )


@dataclass(frozen=True)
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
    devices: dict[str, DeviceConfig]  # full device catalog, keyed by name
    interrupt_controller: str
    aia_guests: int  # VS-level guest interrupt files per hart IMSIC.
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

        required = ("binaries", "machines", "devices")
        missing = [k for k in required if k not in raw]
        if missing:
            raise ValueError(f"Global config {file_name} missing keys: {missing}")

        binaries: BinariesConfig = _parse_binaries(raw["binaries"])

        devices: dict[str, DeviceConfig] = {}
        for k, v in raw["devices"].items():
            device = _parse_device(k, v)
            devices[device.name] = device

        machines = raw["machines"]
        if machine not in machines:
            known = ", ".join(sorted(machines)) or "(none)"
            raise ValueError(f"unknown machine {machine!r}; known machines: {known}")

        return _parse_machine(machines[machine], binaries, machine, devices)

    def __post_init__(self):
        super().__setattr__("dt", build_xen_device_tree(self))
