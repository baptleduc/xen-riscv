# SPDX-License-Identifier: GPL-2.0-only
"""Device tree (FDT) handling: compile a .dts source into a .dtb"""

from __future__ import annotations

import re
import subprocess
from pathlib import Path


def _compile_dts(src: Path, dtb: Path) -> None:
    """Compile a .dts source into dtb with dtc, creating its parent dir."""
    dtb.parent.mkdir(parents=True, exist_ok=True)
    try:
        subprocess.run(
            ["dtc", "-I", "dts", "-O", "dtb", "-o", str(dtb), str(src)],
            check=True,
            capture_output=True,
            text=True,
        )
    except FileNotFoundError as e:
        raise RuntimeError("dtc not found in PATH; install device-tree-compiler") from e
    except subprocess.CalledProcessError as e:
        raise RuntimeError(
            f"dtc failed on {str(src)!r} (exit {e.returncode}):\n{e.stderr}"
        ) from e


def compile_to_dtb(src: Path, out: Path) -> Path:
    """Compile a .dts source to a .dtb under out_dir and return the .dtb path.

    A prebuilt .dtb passes through unchanged.
    """
    if not src.exists():
        raise FileNotFoundError(
            f"Device tree {str(src)!r} not found "
            "(expected a .dts source or prebuilt .dtb)"
        )
    if src.suffix == ".dtb":  # already compiled, nothing to do
        return src
    dtb = out / (src.stem + ".dtb")
    _compile_dts(src, dtb)
    return dtb


def write_dts(text: str, name: str, out_dir: Path) -> Path:
    """Write generated .dts text to <out_dir>/<name>.dts; return its path."""
    src = out_dir / f"{name}.dts"
    src.parent.mkdir(parents=True, exist_ok=True)
    src.write_text(text)
    return src


def aia_irqs_from_dts(source: str, node: str = "fakedev-irq") -> set[int]:
    """Union the IRQ numbers across every `node` block (cells = <irq flags ...>).

    A DomU may pass through more than one fakedev-irq node (e.g. @e000000 and
    @e001000), so collect the irqs from all of them, not just the first.
    """
    text = Path(source).read_text()
    # Anchor the node name to the start of a line (only whitespace before the
    # `name@unit {` header) so mentions in comments or property strings don't
    # match. finditer walks every matching node block.
    blocks = re.finditer(rf"^\s*{re.escape(node)}[^\n{{]*{{(.*?)}}", text, re.S | re.M)
    irqs: set[int] = set()
    for m in blocks:
        irqm = re.search(r"interrupts\s*=\s*<([^>]+)>", m.group(1))
        if not irqm:
            raise ValueError(f"no interrupts in node {node!r} of {source!r}")
        cells = [int(x, 0) for x in irqm.group(1).split()]
        irqs.update(cells[::2])  # every other cell = irq number
    if not irqs:
        raise ValueError(f"node {node!r} not found in {source!r}")
    return irqs
