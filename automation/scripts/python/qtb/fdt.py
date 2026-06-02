# SPDX-License-Identifier: GPL-2.0-only
"""Device tree (FDT) handling: compile a .dts source into a .dtb.

A single compile path backs both the per-DomU partial device trees and
the generated Xen host device tree: each is a .dts source (or a prebuilt
.dtb) that dtc turns into a loadable .dtb. Higher layers build the source
text; this module owns the compile step and the dtc wrapper and depends
on nothing else in the package.
"""

from __future__ import annotations

import subprocess
from pathlib import Path

DTB_OUT_DIR = "./binaries"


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
        raise RuntimeError(
            "dtc not found in PATH; install device-tree-compiler"
        ) from e
    except subprocess.CalledProcessError as e:
        raise RuntimeError(
            f"dtc failed on {str(src)!r} (exit {e.returncode}):\n{e.stderr}"
        ) from e


def compile_to_dtb(source: str, out_dir: str = DTB_OUT_DIR) -> str:
    """Compile a .dts source to a .dtb under out_dir; return the .dtb path.

    A prebuilt .dtb passes through unchanged. The result carries no load
    address: where it is loaded (a `-device loader` module vs `-dtb`) is
    the caller's concern.
    """
    src = Path(source)
    if not src.exists():
        raise FileNotFoundError(
            f"Device tree {str(src)!r} not found "
            "(expected a .dts source or prebuilt .dtb)"
        )
    if src.suffix == ".dtb":  # already compiled, nothing to do
        return source
    dtb = Path(out_dir) / (src.stem + ".dtb")
    _compile_dts(src, dtb)
    return str(dtb)


def write_dts(text: str, name: str, out_dir: str = DTB_OUT_DIR) -> str:
    """Write generated .dts text to <out_dir>/<name>.dts; return its path."""
    src = Path(out_dir) / f"{name}.dts"
    src.parent.mkdir(parents=True, exist_ok=True)
    src.write_text(text)
    return str(src)
