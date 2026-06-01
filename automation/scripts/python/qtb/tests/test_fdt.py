# SPDX-License-Identifier: GPL-2.0-only
"""Tests for fdt.compile_dts and fdt.FDT."""

from __future__ import annotations

import shutil
import subprocess
from pathlib import Path
from unittest import mock

import pytest

import fdt
from fdt import FDT, compile_dts

_HAS_DTC = shutil.which("dtc") is not None
_MINIMAL_DTS = "/dts-v1/;\n/ { };\n"


# ---- compile_dts (dtc wrapper) ----

def test_compile_dts_invokes_dtc_and_creates_parent(tmp_path):
    src = tmp_path / "in.dts"
    src.write_text(_MINIMAL_DTS)
    dtb = tmp_path / "out" / "in.dtb"  # parent does not exist yet

    with mock.patch.object(fdt.subprocess, "run") as run:
        compile_dts(src, dtb)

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
            compile_dts(src, dtb)


def test_compile_dts_propagates_dtc_failure_with_stderr(tmp_path):
    src, dtb = tmp_path / "a.dts", tmp_path / "a.dtb"
    src.write_text(_MINIMAL_DTS)
    err = subprocess.CalledProcessError(
        returncode=1, cmd=["dtc"], stderr="syntax error at line 1")

    with mock.patch.object(fdt.subprocess, "run", side_effect=err):
        with pytest.raises(RuntimeError, match="syntax error at line 1"):
            compile_dts(src, dtb)


# ---- FDT._compile path handling ----

def test_compile_passes_prebuilt_dtb_through_unchanged(tmp_path):
    prebuilt = tmp_path / "tree.dtb"
    prebuilt.write_bytes(b"\xd0\x0d\xfe\xed")

    assert FDT._compile(str(prebuilt)) == str(prebuilt)


def test_compile_missing_source_raises_filenotfound(tmp_path):
    with pytest.raises(FileNotFoundError, match="not found"):
        FDT._compile(str(tmp_path / "nope.dts"))


def test_compile_dts_source_goes_to_out_dir_with_dtb_suffix(tmp_path):
    src = tmp_path / "domu1.dts"
    src.write_text(_MINIMAL_DTS)
    out = tmp_path / "binaries"

    with mock.patch.object(fdt, "compile_dts") as compile_mock:
        result = FDT._compile(str(src), out_dir=str(out))

    assert result == str(out / "domu1.dtb")
    compile_mock.assert_called_once_with(src, out / "domu1.dtb")


# ---- FDT constructors ----

def test_from_file_with_prebuilt_dtb(tmp_path):
    prebuilt = tmp_path / "host.dtb"
    prebuilt.write_bytes(b"\xd0\x0d\xfe\xed")

    obj = FDT.from_file(str(prebuilt))

    assert obj.source == str(prebuilt)
    assert obj.dtb == str(prebuilt)


@pytest.mark.skipif(not _HAS_DTC, reason="dtc not installed")
def test_from_text_writes_source_and_compiles(tmp_path, monkeypatch):
    # FDT writes the compiled .dtb under DTB_OUT_DIR ("./binaries"),
    # relative to cwd; run inside tmp_path to avoid touching the repo.
    monkeypatch.chdir(tmp_path)

    obj = FDT.from_text(_MINIMAL_DTS, name="unit", out_dir=str(tmp_path))

    assert Path(obj.source).read_text() == _MINIMAL_DTS
    assert obj.source == str(tmp_path / "unit.dts")
    assert Path(obj.dtb).is_file()
    assert Path(obj.dtb).suffix == ".dtb"
