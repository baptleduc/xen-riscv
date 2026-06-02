# SPDX-License-Identifier: GPL-2.0-only
"""Generate the Xen host device tree (-dtb) for the qtb riscv64 tests.

Replaces the shell port's generate_base_dts()/generate_dtb(), which ran
QEMU `dumpdtb` and spliced the DomU nodes into the dumped tree with
sed/awk. Here the QEMU "virt" platform layout is a frozen, checked-in
source (dts/host-<interrupt_controller>.dts); we only generate the
dom0less `xen,domain` nodes from the TestConfig and inject them into
/chosen. The result is returned as an FDT, so the host tree and the
per-DomU trees share the same compile path. No QEMU invocation needed.
"""

from __future__ import annotations

import textwrap
from pathlib import Path
from typing import TYPE_CHECKING

from fdt import compile_to_dtb, write_dts

if TYPE_CHECKING:
    from config import DomuConfig, TestConfig

# Directory holding the frozen platform base device trees.
DTS_DIR = Path(__file__).resolve().parent / "dts"

# Marker in the base dts where the dom0less domains are injected.
_DOMAINS_MARKER = "/* @DOMAINS@ */"

# Token in the base dts cpu nodes' mmu-type, replaced by the Xen
# (host) MMU type from the TestConfig.
_MMU_TYPE_MARKER = "@MMU_TYPE@"

# Per-domain RAM, in KiB pairs <hi lo>; matches the shell port's
# fixed `memory = <0 0x40000>` (256 MiB).
_DOMU_MEMORY = "<0x0 0x40000>"


def _file_size(path: str) -> int:
    return Path(path).stat().st_size


def _module_node(addr: int, size: int, *compatible: str,
                 bootargs: str = "") -> str:
    """A multiboot module node (kernel/ramdisk/device-tree)."""
    compat = ", ".join(f'"{c}"' for c in compatible)
    body = [f"compatible = {compat};", f"reg = <0x{addr:x} 0x{size:x}>;"]
    if bootargs:
        body.append(f'bootargs = "{bootargs}";')
    inner = textwrap.indent("\n".join(body), "\t")
    return f"module@{addr:x} {{\n{inner}\n}};"


def _domain_node(index: int, domu: DomuConfig) -> str:
    """A single dom0less `xen,domain` node, mirroring generate_domu()."""
    body = [
        "#address-cells = <1>;",
        "#size-cells = <1>;",
        'compatible = "xen,domain";',
        f"memory = {_DOMU_MEMORY};",
        f"cpus = <{domu.vcpu}>;",
        f'mmu-type = "riscv,{domu.mmu_type}";',
        _module_node(domu.kernel.addr, _file_size(domu.kernel.path),
                     "multiboot,kernel", "multiboot,module",
                     bootargs=domu.bootargs),
        _module_node(domu.initrd.addr, _file_size(domu.initrd.path),
                     "multiboot,ramdisk", "multiboot,module"),
        _module_node(domu.fdt.addr, _file_size(domu.fdt.path),
                     "multiboot,device-tree", "multiboot,module"),
    ]
    inner = textwrap.indent("\n".join(body), "\t")
    return f"DOMU{index} {{\n{inner}\n}};"


def _render_xen_dts(tc: TestConfig) -> str:
    """Render the Xen host device tree source text for `tc`."""
    base = DTS_DIR / f"host-{tc.interrupt_controller}.dts"
    if not base.exists():
        raise FileNotFoundError(
            f"No frozen platform device tree for interrupt controller "
            f"{tc.interrupt_controller!r}: {base} not found"
        )

    text = base.read_text()
    for marker in (_DOMAINS_MARKER, _MMU_TYPE_MARKER):
        if marker not in text:
            raise RuntimeError(f"{base} is missing the {marker} marker")

    text = text.replace(_MMU_TYPE_MARKER, tc.mmu_type)

    chosen = [f'xen,xen-bootargs = "{tc.xen_bootargs}";']
    chosen += [_domain_node(i + 1, d) for i, d in enumerate(tc.domus)]
    return text.replace(_DOMAINS_MARKER, "\n".join(chosen))


def build_device_trees(tc: TestConfig) -> str:
    """Compile every device tree for `tc`; return the Xen host .dtb path.

    Compiles each DomU's partial tree in place (its `fdt.path` moves from
    .dts source to the built .dtb), then renders and compiles the Xen
    host tree from the now-known module sizes. Also stored on
    `tc.host_fdt`.
    """
    for domu in tc.domus:
        domu.fdt.path = compile_to_dtb(domu.fdt.path)
    src = write_dts(_render_xen_dts(tc), name=tc.name)
    tc.host_fdt = compile_to_dtb(src)
    return tc.host_fdt
