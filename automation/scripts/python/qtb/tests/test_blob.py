# SPDX-License-Identifier: GPL-2.0-only
"""Tests for blob.Blob."""

from __future__ import annotations

import dataclasses

from blob import Blob


def test_blob_holds_path_and_addr():
    b = Blob(path="/boot/Image.gz", addr=0x808EF000)
    assert b.path == "/boot/Image.gz"
    assert b.addr == 0x808EF000


def test_blob_is_a_dataclass_with_expected_fields():
    fields = {f.name for f in dataclasses.fields(Blob)}
    assert fields == {"path", "addr"}


def test_blob_equality_by_value():
    assert Blob("k", 1) == Blob("k", 1)
    assert Blob("k", 1) != Blob("k", 2)
