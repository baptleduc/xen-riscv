# SPDX-License-Identifier: GPL-2.0-only
"""Tests for fdt._compile_dts, fdt.compile_to_dtb and fdt.write_dts."""

from __future__ import annotations

import shutil
import subprocess
from pathlib import Path
from unittest import mock

import pytest

import fdt
from fdt import _compile_dts, compile_to_dtb, write_dts

_HAS_DTC = shutil.which("dtc") is not None
_MINIMAL_DTS = "/dts-v1/;\n/ { };\n"


# ---- _compile_dts (dtc wrapper) ----

def test_compile_dts_invokes_dtc_and_creates_parent(tmp_path):
    src = tmp_path / "in.dts"
    src.write_text(_MINIMAL_DTS)
    dtb = tmp_path / "out" / "in.dtb"  # parent does not exist yet

    with mock.patch.object(fdt.subprocess, "run") as run:
        _compile_dts(src, dtb)

    assert dtb.parent.is_dir()
    run.assert_called_once()
    argv = run.call_args.args[0]
    assert argv == ["dtc", "-I", "dts", "-O", "dtb",
                    "-o", str(dtb), str(src)]
    assert run.call_args.kwargs["check"] is True
    assert run.call_args.kwargs["capture_output"] is True


def test_compile_dts_missing_dtc_raises_runtimeerror(tmp_path):
    src, dtb = tmp_path / "a.dts", tmp_path / "a.dtb"
    src.write_text(_MINIMAL_DTS)

    with mock.patch.object(fdt.subprocess, "run",
                           side_effect=FileNotFoundError):
        with pytest.raises(RuntimeError, match="dtc not found"):
            _compile_dts(src, dtb)


def test_compile_dts_propagates_dtc_failure_with_stderr(tmp_path):
    src, dtb = tmp_path / "a.dts", tmp_path / "a.dtb"
    src.write_text(_MINIMAL_DTS)
    err = subprocess.CalledProcessError(
        returncode=1, cmd=["dtc"], stderr="syntax error at line 1")

    with mock.patch.object(fdt.subprocess, "run", side_effect=err):
        with pytest.raises(RuntimeError, match="syntax error at line 1"):
            _compile_dts(src, dtb)


# ---- compile_to_dtb path handling ----

def test_compile_to_dtb_passes_prebuilt_dtb_through_unchanged(tmp_path):
    prebuilt = tmp_path / "tree.dtb"
    prebuilt.write_bytes(b"\xd0\x0d\xfe\xed")

    assert compile_to_dtb(str(prebuilt)) == str(prebuilt)


def test_compile_to_dtb_missing_source_raises_filenotfound(tmp_path):
    with pytest.raises(FileNotFoundError, match="not found"):
        compile_to_dtb(str(tmp_path / "nope.dts"))


def test_compile_to_dtb_source_goes_to_out_dir_with_dtb_suffix(tmp_path):
    src = tmp_path / "domu1.dts"
    src.write_text(_MINIMAL_DTS)
    out = tmp_path / "binaries"

    with mock.patch.object(fdt, "_compile_dts") as compile_mock:
        result = compile_to_dtb(str(src), out_dir=str(out))

    assert result == str(out / "domu1.dtb")
    compile_mock.assert_called_once_with(src, out / "domu1.dtb")


# ---- write_dts ----

def test_write_dts_writes_source_under_out_dir(tmp_path):
    src = write_dts(_MINIMAL_DTS, name="unit", out_dir=str(tmp_path))

    assert src == str(tmp_path / "unit.dts")
    assert Path(src).read_text() == _MINIMAL_DTS


@pytest.mark.skipif(not _HAS_DTC, reason="dtc not installed")
def test_write_then_compile_produces_dtb(tmp_path):
    src = write_dts(_MINIMAL_DTS, name="unit", out_dir=str(tmp_path))
    dtb = compile_to_dtb(src, out_dir=str(tmp_path))

    assert Path(dtb).is_file()
    assert Path(dtb).suffix == ".dtb"
