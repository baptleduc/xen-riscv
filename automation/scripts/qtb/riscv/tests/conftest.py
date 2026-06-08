# SPDX-License-Identifier: GPL-2.0-only
"""Shared pytest fixtures for the qtb unit tests."""

from __future__ import annotations

import pytest


@pytest.fixture
def make_file(tmp_path):
    """Return a factory creating a file of `size` bytes, yielding its path."""

    def _make(name: str, size: int = 16) -> str:
        p = tmp_path / name
        p.write_bytes(b"\0" * size)
        return str(p)

    return _make
