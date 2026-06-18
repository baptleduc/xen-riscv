# SPDX-License-Identifier: GPL-2.0-only
"""Path helpers: resolve project-relative paths."""

from __future__ import annotations

import os
import tempfile
from functools import lru_cache
from pathlib import Path

# Every relative path in this module is resolved against BASE_DIR
BASE_DIR = Path(__file__).resolve().parent

# Build artifacts (qemu, firmware, xen, DomU kernel/initrd) are resolved
# against this directory, overridable so CI can point at its own artifact
# store.
_BINARIES_DIR_ENV = "QTB_BINARIES_DIR"
_BINARIES_DIR_DEFAULT = "binaries"


@lru_cache(maxsize=1)
def _temp_dir_handle() -> tempfile.TemporaryDirectory:
    return tempfile.TemporaryDirectory(prefix="qtb-")


def temp_dir() -> Path:
    """Process-wide scratch dir for generated/compiled artifacts (singleton)."""
    return Path(_temp_dir_handle().name)


def cleanup_temp_dir() -> None:
    """Remove the scratch dir and clear the cache."""
    _temp_dir_handle().cleanup()
    _temp_dir_handle.cache_clear()


def resolve_path(file_name: str) -> Path:
    """Resolve `file_name` against BASE_DIR; absolute paths pass through."""
    return _resolve_under(file_name, BASE_DIR)


def binaries_dir() -> Path:
    """Build-artifact dir from $QTB_BINARIES_DIR (default ./binaries)."""
    raw = os.environ.get(_BINARIES_DIR_ENV, _BINARIES_DIR_DEFAULT)
    d = Path(raw)
    return d if d.is_absolute() else BASE_DIR / d


def resolve_binary(file_name: str) -> Path:
    """Resolve a build artifact against $QTB_BINARIES_DIR; absolute pass through."""
    return _resolve_under(file_name, binaries_dir())


def _resolve_under(file_name: str, base: Path) -> Path:
    p = Path(file_name)
    path = p if p.is_absolute() else base / p
    if not path.exists():
        raise FileNotFoundError(f"cannot resolve {str(path)!r}: does not exist")
    return path
