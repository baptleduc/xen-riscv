# SPDX-License-Identifier: GPL-2.0-only
"""Unit tests for the device-tree compile path (dt.py)."""

from __future__ import annotations

import shutil
from pathlib import Path
from unittest import mock

import pytest

import dt
from dt import _compile_dts, compile_to_dtb, write_dts

_HAS_DTC = shutil.which("dtc") is not None
_MINIMAL_DTS = "/dts-v1/;\n/ { };\n"


# ---- _compile_dts (dtc wrapper) ----


def test_compile_dts_invokes_dtc_and_creates_parent(tmp_path):
    src = tmp_path / "in.dts"
    src.write_text(_MINIMAL_DTS)
    dtb = tmp_path / "out" / "in.dtb"  # parent does not exist yet

    with mock.patch.object(dt.subprocess, "run") as run:
        _compile_dts(src, dtb)

    assert dtb.parent.is_dir()
    run.assert_called_once()
    argv = run.call_args.args[0]
    assert argv == ["dtc", "-I", "dts", "-O", "dtb", "-o", str(dtb), str(src)]
    assert run.call_args.kwargs["check"] is True
    assert run.call_args.kwargs["capture_output"] is True


def test_compile_dts_missing_dtc_raises_runtimeerror(tmp_path):
    src, dtb = tmp_path / "a.dts", tmp_path / "a.dtb"
    src.write_text(_MINIMAL_DTS)

    with mock.patch.object(dt.subprocess, "run", side_effect=FileNotFoundError):
        with pytest.raises(RuntimeError, match="dtc not found"):
            _compile_dts(src, dtb)


# ---- compile_to_dtb path handling ----


def test_compile_to_dtb_passes_prebuilt_through_without_compiling(tmp_path):
    prebuilt = tmp_path / "tree.dtb"
    prebuilt.write_bytes(b"\xd0\x0d\xfe\xed")

    with mock.patch.object(dt, "_compile_dts") as compile_dts:
        result = compile_to_dtb(prebuilt, tmp_path)

    compile_dts.assert_not_called()
    assert result == prebuilt


def test_compile_to_dtb_missing_source_raises_filenotfound(tmp_path):
    with pytest.raises(FileNotFoundError, match="not found"):
        compile_to_dtb(tmp_path / "nope.dts", tmp_path)


def test_compile_to_dtb_source_goes_to_out_dir_with_dtb_suffix(tmp_path):
    src = tmp_path / "domu-fakedev0-uart0.dts"
    src.write_text(_MINIMAL_DTS)
    out = tmp_path / "binaries"

    with mock.patch.object(dt, "_compile_dts") as compile_mock:
        result = compile_to_dtb(src, out)

    assert result == out / "domu-fakedev0-uart0.dtb"
    compile_mock.assert_called_once_with(src, out / "domu-fakedev0-uart0.dtb")


# ---- write_dts ----


def test_write_dts_writes_source_under_out_dir(tmp_path):
    src = write_dts(_MINIMAL_DTS, name="unit", out_dir=tmp_path)

    assert src == tmp_path / "unit.dts"
    assert src.read_text() == _MINIMAL_DTS


@pytest.mark.skipif(not _HAS_DTC, reason="dtc not installed")
def test_write_then_compile_produces_dtb(tmp_path):
    src = write_dts(_MINIMAL_DTS, name="unit", out_dir=tmp_path)
    dtb = compile_to_dtb(src, tmp_path)

    assert dtb.is_file()
    assert dtb.suffix == ".dtb"


# ---- irq_from_dts ----


def test_irq_from_dts_extracts_irq_cells(tmp_path):
    # A comment mentioning the node by name, plus an unrelated node with its
    # own interrupts, must not fool the extractor: it has to read the real
    # fakedev-irq node and drop the flag cells.
    dts = tmp_path / "domu.dts"
    dts.write_text(
        "/dts-v1/;\n"
        "/* the fakedev-irq@e000000 line lives in /passthrough */\n"
        "/ {\n"
        "    serial@11001000 {\n"
        "        interrupts = <11 4>;\n"
        "    };\n"
        "    fakedev-irq@e000000 {\n"
        '        compatible = "mchp,fakedev-irq";\n'
        "        interrupts = <15 1 16 1>;\n"
        "    };\n"
        "};\n"
    )
    assert dt.irq_from_dts(str(dts)) == {15, 16}


def test_irq_from_dts_unions_multiple_nodes(tmp_path):
    # A DomU may pass through more than one fakedev-irq node; the extractor
    # must union the irqs across all of them, not stop at the first.
    dts = tmp_path / "domu.dts"
    dts.write_text(
        "/dts-v1/;\n"
        "/ {\n"
        "    fakedev-irq@e000000 {\n"
        "        interrupts = <15 1 16 1>;\n"
        "    };\n"
        "    fakedev-irq@e001000 {\n"
        "        interrupts = <17 1 18 1>;\n"
        "    };\n"
        "};\n"
    )
    assert dt.irq_from_dts(str(dts)) == {15, 16, 17, 18}


def test_irq_from_dts_node_with_subnode_before(tmp_path):
    # fakedev-irq has a child subnode of its own; the extractor must not
    # stop at the subnode's closing brace and must not read interrupts
    # from inside the subnode.
    dts = tmp_path / "domu.dts"
    dts.write_text(
        "/dts-v1/;\n"
        "/ {\n"
        "    fakedev-irq@e000000 {\n"
        "        interrupts = <15 1 16 1>;\n"
        "        child-node {\n"
        "            interrupts = <99 1>;\n"
        "        };\n"
        "    };\n"
        "};\n"
    )
    assert dt.irq_from_dts(str(dts)) == {15, 16}


def test_irq_from_dts_node_with_subnode_after(tmp_path):
    # fakedev-irq has a child subnode of its own; the extractor must not
    # stop at the subnode's closing brace and must not read interrupts
    # from inside the subnode.
    dts = tmp_path / "domu.dts"
    dts.write_text(
        "/dts-v1/;\n"
        "/ {\n"
        "    fakedev-irq@e000000 {\n"
        "        child-node {\n"
        "            interrupts = <99 1>;\n"
        "        };\n"
        "        interrupts = <15 1 16 1>;\n"
        "    };\n"
        "};\n"
    )
    assert dt.irq_from_dts(str(dts)) == {15, 16}


def test_irq_from_dts_missing_node_raises(tmp_path):
    dts = tmp_path / "domu.dts"
    dts.write_text("/dts-v1/;\n/ { };\n")
    with pytest.raises(ValueError, match="not found"):
        dt.irq_from_dts(str(dts))
