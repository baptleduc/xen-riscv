# SPDX-License-Identifier: GPL-2.0-only
"""Shared pytest fixtures and import-path wiring for the qtb tests.

The qtb modules use flat absolute imports (``from blob import Blob``),
so the qtb package root must be on ``sys.path``. ``riscv64_test_machine``
additionally imports ``qemu.qtb``, which lives under QEMU's python tree
reached through the ``qemu_qtb`` symlink; we expose that too so the
machine tests can import (they ``importorskip`` if it is still absent).
"""

from __future__ import annotations

import sys
from pathlib import Path

import pytest

QTB_ROOT = Path(__file__).resolve().parent.parent

if str(QTB_ROOT) not in sys.path:
    sys.path.insert(0, str(QTB_ROOT))

# qemu_qtb -> .../qemu/qtb ; the importable `qemu` package root is its
# grandparent (.../python). Add it so `import qemu.qtb` resolves.
_qtb_link = QTB_ROOT / "qemu_qtb"
if _qtb_link.exists():
    _qemu_python = _qtb_link.resolve().parent.parent
    if str(_qemu_python) not in sys.path:
        sys.path.insert(0, str(_qemu_python))


@pytest.fixture
def make_file(tmp_path):
    """Return a factory creating a file of `size` bytes, yielding its path."""

    def _make(name: str, size: int = 16) -> str:
        p = tmp_path / name
        p.write_bytes(b"\0" * size)
        return str(p)

    return _make
