# SPDX-License-Identifier: GPL-2.0-only
"""Build the Xen host device tree for a MachineConfig.

Generate the DTBs from their Jinja2 templates in this order, because
step 2 depends on the artifacts of step 1:

    1. Each DomU partial DT (dts/qemu-domu.dts.j2).
    2. The host DT (dts/qemu-host.dts.j2): the Xen MMU type plus one
       `xen,domain` node per DomU. Each such node embeds its DomU DTB's
       load address and size, so the DomU DTB from step 1 must already
       be compiled to know that size.
"""

from __future__ import annotations

from dataclasses import dataclass
from functools import lru_cache
from pathlib import Path
from typing import TYPE_CHECKING

from jinja2 import Environment, FileSystemLoader

from paths import resolve_path, temp_dir
from dt import compile_to_dtb, write_dts

if TYPE_CHECKING:
    from config import DeviceConfig, DomuConfig, MachineConfig

# Directory holding the Jinja2 platform device tree templates.
_DTS_DIR = "dts"


@dataclass(frozen=True)
class DeviceTree:
    """Compiled device trees for one machine launch."""

    dts: Path
    dtb: Path
    addr: int | None = None  # optional, only set by domu


def _file_size(path: Path) -> int:
    return path.stat().st_size


def _domu_data(index: int, size_dtb: int, domu: DomuConfig) -> dict:
    """Template data for one dom0less `xen,domain` node and its modules."""
    assert domu.dt.addr is not None, "addr must be set in case of domu"
    try:
        kernel_fsize = _file_size(domu.kernel.path)
    except FileNotFoundError as e:
        e.add_note(f"domu{index} kernel path")
        raise
    try:
        initrd_fsize = _file_size(domu.initrd.path)
    except FileNotFoundError as e:
        e.add_note(f"domu{index} initrd path")
        raise

    return {
        "index": index,
        "vcpu": domu.vcpu,
        "mmu_type": domu.mmu_type,
        "memory_hi": domu.memory[0],
        "memory_lo": domu.memory[1],
        "modules": [
            {
                "addr": domu.kernel.addr,
                "size": kernel_fsize,
                "compat": ["multiboot,kernel", "multiboot,module"],
                "bootargs": domu.bootargs,
            },
            {
                "addr": domu.initrd.addr,
                "size": initrd_fsize,
                "compat": ["multiboot,ramdisk", "multiboot,module"],
            },
            {
                "addr": domu.dt.addr,
                "size": size_dtb,
                "compat": ["multiboot,device-tree", "multiboot,module"],
            },
        ],
    }


@lru_cache(maxsize=1)
def _env() -> Environment:
    return Environment(
        loader=FileSystemLoader(resolve_path(_DTS_DIR)),
        keep_trailing_newline=True,
    )


def _render_domu_dts(
    devices: frozenset[DeviceConfig], interrupt_controller: str
) -> str:
    """Render a DomU partial device tree (pfdt) for `devices`."""
    tmpl = _env().get_template("qemu-domu.dts.j2")
    return tmpl.render(devices=devices, interrupt_controller=interrupt_controller)


def _render_xen_dts(machine: MachineConfig) -> str:
    """Render the Xen host device tree source text for `machine`."""
    tmpl = _env().get_template("qemu-host.dts.j2")
    domus = [
        _domu_data(index=i, size_dtb=_file_size(domu.dt.dtb), domu=domu)
        for (i, domu) in enumerate(machine.domus, 1)
    ]
    return tmpl.render(
        ncpus=machine.pcpu,
        mmu_type=machine.mmu_type,
        xen_bootargs=machine.xen_bootargs,
        interrupt_controller=machine.interrupt_controller,
        # Number of address bits needed to select one of aia_guests VS-mode
        # guest interrupt files (index 0 reserved, unusable).
        guest_index_bits=machine.aia_guests.bit_length(),
        domus=domus,
        devices=machine.devices,
    )


def build_domu_partial_device_tree(
    devices: frozenset[DeviceConfig], addr: int, index: int, interrupt_controller: str
) -> DeviceTree:
    """Compile the DomU partial device tree for `devices` into the scratch dir."""
    out = temp_dir()
    dts: Path = write_dts(
        _render_domu_dts(devices, interrupt_controller), f"domu{index}", out
    )
    dtb: Path = compile_to_dtb(dts, out)
    return DeviceTree(dts=dts, dtb=dtb, addr=addr)


def build_xen_device_tree(machine: MachineConfig) -> DeviceTree:
    """Compile `machine` device tree into the shared scratch dir."""
    out = temp_dir()
    dts: Path = write_dts(_render_xen_dts(machine), machine.name, out)
    dtb: Path = compile_to_dtb(dts, out)
    return DeviceTree(dts=dts, dtb=dtb)
