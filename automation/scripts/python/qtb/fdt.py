# SPDX-License-Identifier: GPL-2.0-only
"""Device tree (FDT) handling: compile a .dts source into a .dtb.

A single FDT type backs both the per-DomU partial device trees and the
generated Xen host device tree: each is ultimately a .dts source (or a
prebuilt .dtb) that dtc turns into a loadable .dtb. Higher layers build
the source text; this module owns the compile step and the dtc wrapper
and depends on nothing else in the package.
"""

from __future__ import annotations

import subprocess
from dataclasses import dataclass, field
from pathlib import Path

DTB_OUT_DIR = "./binaries"


def compile_dts(src: Path, dtb: Path) -> None:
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


@dataclass
class FDT:
    """A device tree file: a .dts source (or prebuilt .dtb) and its blob.

    On construction the source is compiled to a .dtb under DTB_OUT_DIR
    (a prebuilt .dtb passes through unchanged); the loadable blob path
    is `dtb`. An FDT carries no load address: where it is loaded (a
    `-device loader` module vs `-dtb`) is the caller's concern.
    """

    source: str
    dtb: str = field(init=False)

    def __post_init__(self) -> None:
        self.dtb = self._compile(self.source)

    @classmethod
    def from_file(cls, path: str) -> "FDT":
        """Build from an existing .dts source or prebuilt .dtb on disk."""
        return cls(source=path)

    @classmethod
    def from_text(cls, text: str, name: str, *,
                  out_dir: str = DTB_OUT_DIR) -> "FDT":
        """Build from generated .dts text, written to <out_dir>/<name>.dts."""
        src = Path(out_dir) / f"{name}.dts"
        src.parent.mkdir(parents=True, exist_ok=True)
        src.write_text(text)
        return cls(source=str(src))

    @staticmethod
    def _compile(source: str, out_dir: str = DTB_OUT_DIR) -> str:
        """Compile source to a .dtb under out_dir; pass prebuilt .dtb through."""
        dts = Path(source)
        if not dts.exists():
            raise FileNotFoundError(
                f"Device tree {str(dts)!r} not found "
                "(expected a .dts source or prebuilt .dtb)"
            )
        if dts.suffix == ".dtb":  # already compiled, nothing to do
            return source
        dtb = Path(out_dir) / (dts.stem + ".dtb")
        compile_dts(dts, dtb)
        return str(dtb)
