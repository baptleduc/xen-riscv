# SPDX-License-Identifier: GPL-2.0-only
"""A generic loadable binary blob (kernel, initrd, device tree, ...)."""

from __future__ import annotations

from dataclasses import dataclass
from pathlib import Path


@dataclass
class Blob:
    """A loadable binary blob: a path and its guest physical load address."""

    path: Path
    addr: int
