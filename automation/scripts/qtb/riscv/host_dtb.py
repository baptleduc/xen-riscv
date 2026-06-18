# SPDX-License-Identifier: GPL-2.0-only
"""Build the Xen host device tree for a MachineConfig.

Fills a frozen base .dts (chosen by pcpu count + interrupt controller) with the
Xen MMU type and one `xen,domain` node per DomU, then compiles host and DomU
trees.
"""

from __future__ import annotations

import textwrap
from dataclasses import dataclass
from pathlib import Path
from typing import TYPE_CHECKING

from paths import resolve_path, temp_dir
from fdt import compile_to_dtb, write_dts

if TYPE_CHECKING:
    from config import DomuConfig, MachineConfig

# Directory holding the frozen platform base device trees.
_DTS_DIR = "dts"

# Marker in the base dts where the dom0less domains are injected.
_DOMAINS_MARKER = "/* @DOMAINS@ */"

# Token in the base dts cpu nodes' mmu-type, replaced by the Xen
# (host) MMU type from the MachineConfig.
_MMU_TYPE_MARKER = "@MMU_TYPE@"

# Per-domain RAM, in KiB pairs <hi lo>
_DOMU_MEMORY = "<0x0 0x40000>"


@dataclass(frozen=True)
class DeviceTreesBlob:
    """Compiled device trees for one machine launch."""

    host_dtb: Path
    domu_dtbs: list[Path]


def _file_size(path: Path) -> int:
    return Path(path).stat().st_size


def _module_node(addr: int, size: int, *compatible: str, bootargs: str = "") -> str:
    """A multiboot module node (kernel/ramdisk/device-tree)."""
    compat = ", ".join(f'"{c}"' for c in compatible)
    body = [f"compatible = {compat};", f"reg = <0x{addr:x} 0x{size:x}>;"]
    if bootargs:
        body.append(f'bootargs = "{bootargs}";')
    inner = textwrap.indent("\n".join(body), "\t")
    return f"module@{addr:x} {{\n{inner}\n}};"


def _domain_node(index: int, size_dtb: int, domu: DomuConfig) -> str:
    """A single dom0less `xen,domain` node, mirroring generate_domu()."""
    body = [
        "#address-cells = <1>;",
        "#size-cells = <1>;",
        'compatible = "xen,domain";',
        f"memory = {_DOMU_MEMORY};",
        f"cpus = <{domu.vcpu}>;",
        f'mmu-type = "riscv,{domu.mmu_type}";',
        _module_node(
            domu.kernel.addr,
            _file_size(domu.kernel.path),
            "multiboot,kernel",
            "multiboot,module",
            bootargs=domu.bootargs,
        ),
        _module_node(
            domu.initrd.addr,
            _file_size(domu.initrd.path),
            "multiboot,ramdisk",
            "multiboot,module",
        ),
        _module_node(
            domu.fdt.addr,
            size_dtb,
            "multiboot,device-tree",
            "multiboot,module",
        ),
    ]
    inner = textwrap.indent("\n".join(body), "\t")
    return f"DOMU{index} {{\n{inner}\n}};"


def _render_xen_dts(machine: MachineConfig, domu_dtbs: list[Path]) -> str:
    """Render the Xen host device tree source text for `machine`."""
    base = _DTS_DIR + "/" + f"host-{machine.pcpu}smp-{machine.interrupt_controller}.dts"
    base_path: Path = resolve_path(base)

    if not base_path.exists():
        raise FileNotFoundError(
            f"No frozen platform device tree for {machine.pcpu}smp "
            f"{machine.interrupt_controller!r}: {base} not found"
        )

    text = base_path.read_text()
    for marker in (_DOMAINS_MARKER, _MMU_TYPE_MARKER):
        if marker not in text:
            raise RuntimeError(f"{base} is missing the {marker} marker")

    text = text.replace(_MMU_TYPE_MARKER, machine.mmu_type)

    chosen = [f'xen,xen-bootargs = "{machine.xen_bootargs}";']
    chosen += [
        _domain_node(i + 1, _file_size(dtb), d)
        for i, (d, dtb) in enumerate(zip(machine.domus, domu_dtbs))
    ]
    return text.replace(_DOMAINS_MARKER, "\n".join(chosen))


def build_device_trees(machine: MachineConfig) -> DeviceTreesBlob:
    """Compile every device tree for `machine` into the shared scratch dir."""
    out = temp_dir()
    domu_dtbs: list[Path] = [
        compile_to_dtb(domu.fdt.path, out) for domu in machine.domus
    ]
    src: Path = write_dts(_render_xen_dts(machine, domu_dtbs), machine.name, out)
    host_dtb: Path = compile_to_dtb(src, out)
    return DeviceTreesBlob(host_dtb=host_dtb, domu_dtbs=domu_dtbs)
