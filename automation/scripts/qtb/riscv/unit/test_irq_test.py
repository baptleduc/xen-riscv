# SPDX-License-Identifier: GPL-2.0-only
"""Unit tests for the irq-vcpu test type (irq_test.py)."""

from __future__ import annotations

from unittest import mock

import pytest

from irq_test import irq_test
from config import MachineConfig
from conftest import DEVICES
from config import _parse_device

_PROC_INTERRUPTS = (
    "           CPU0       CPU1       CPU2       \n"
    " 10:        277        244        257 RISC-V INTC   5 Edge      riscv-timer\n"
    " 11:          7          0          0 APLIC-MSI-d000000.aplic  11 Level   -fasteoi   ttyS0\n"
    " 12:          0          1          2 APLIC-MSI-d000000.aplic  15 Edge    -fasteoi   fakedev-irq\n"
    " 13:          0          3          0 APLIC-MSI-d000000.aplic  16 Edge    -fasteoi   fakedev-irq\n"
    "IPI0:         6         22         15  Rescheduling interrupts\n"
    "IPI1:       131        304        251  Function call interrupts\n"
)

_PROC_INTERRUPTS_NO_FAKEDEV = (
    "           CPU0       CPU1       CPU2\n"
    "    10:        277        244        257 RISC-V INTC   5 Edge      riscv-timer\n"
    "    11:          0          1          2 APLIC-MSI-d000000.aplic  15 Level   -fasteoi   ttyS0\n"
    "    12:          0          0          1 APLIC-MSI-d000000.aplic  16 Level   -fasteoi   ttyS0\n"
)


# ---- _parse_interrupts ----


def test_parse_interrupts_returns_only_fakedev_lines():
    rows = irq_test._parse_interrupts(_PROC_INTERRUPTS)
    assert [r.linux_irq for r in rows] == [12, 13]


def test_parse_interrupts_extracts_all_fields():
    rows = irq_test._parse_interrupts(_PROC_INTERRUPTS)

    first = rows[0]
    assert first.linux_irq == 12
    assert first.per_cpu_count == [0, 1, 2]
    assert first.hwirq == 15
    assert first.description == "APLIC-MSI-d000000.aplic"

    second = rows[1]
    assert second.linux_irq == 13
    assert second.per_cpu_count == [0, 3, 0]
    assert second.hwirq == 16
    assert second.description == "APLIC-MSI-d000000.aplic"


def test_parse_interrupts_chip_name_with_spaces():
    text = " 14:  0  1  2 RISC-V INTC  15 Edge  -fasteoi  fakedev-irq\n"
    row = irq_test._parse_interrupts(text)[0]
    assert row.hwirq == 15
    assert row.description == "RISC-V INTC"


def test_parse_interrupts_no_fakedev_returns_empty():
    assert irq_test._parse_interrupts(_PROC_INTERRUPTS_NO_FAKEDEV) == []


def test_parse_interrupts_empty_input_returns_empty():
    assert irq_test._parse_interrupts("") == []


def test_parse_interrupts_malformed_fakedev_line_raises():
    with pytest.raises(RuntimeError):
        irq_test._parse_interrupts("garbage fakedev-irq line\n")


# ---- helpers ----


def _irq_line(hwirq, counts, *, linux_irq=12, desc="APLIC-MSI-d000000.aplic"):
    return irq_test.IrqLine(
        linux_irq=linux_irq,
        per_cpu_count=list(counts),
        hwirq=hwirq,
        description=desc,
    )


class _FakeVM:
    """Records the irqs injected over qtest; stands in for RiscvTestMachine."""

    def __init__(self):
        self.injected = []

    def inject_irq(self, hwirq):
        self.injected.append(hwirq)


# ---- _irq_line_for_hwirq ----


def test_get_irq_line_returns_matching_hwirq():
    lines = [_irq_line(15, [0, 1, 2]), _irq_line(16, [0, 3, 0])]
    got = irq_test._irq_line_for_hwirq(lines, 16)
    assert got.hwirq == 16
    assert got.per_cpu_count == [0, 3, 0]


def test_get_irq_line_unknown_hwirq_raises():
    with pytest.raises(RuntimeError):
        irq_test._irq_line_for_hwirq([_irq_line(15, [0, 1, 2])], 99)


def test_get_irq_line_empty_raises():
    with pytest.raises(RuntimeError):
        irq_test._irq_line_for_hwirq([], 15)


# ---- _expect_irq_on_vcpu ----


def _executor(monkeypatch, snapshots):
    """Feed `_expect_irq_on_vcpu` a scripted sequence of /proc/interrupts reads.

    The first read is the baseline (before injection); the rest are poll
    iterations. The last snapshot repeats once exhausted so deadline-bound
    tests keep getting the same counters.
    """
    it = iter(snapshots)
    last = [None]

    def _next(_cons):
        try:
            last[0] = next(it)
        except StopIteration:
            pass
        return last[0]

    monkeypatch.setattr(irq_test, "_read_fakedev_interrupts", _next)
    monkeypatch.setattr(irq_test.time, "sleep", lambda _s: None)


def test_expect_irq_on_vcpu_injects_and_passes_on_one_new_hit(monkeypatch):
    vm = _FakeVM()
    # Poll reads only; the baseline is passed in as count_before.
    _executor(monkeypatch, [[_irq_line(15, [0, 1, 0])]])  # one new hit on vcpu1

    irq_test._expect_irq_on_vcpu(
        vm, object(), domu_id=1, vcpu=1, hwirq=15, timeout=5, count_before=0
    )

    assert vm.injected == [15]


def test_expect_irq_on_vcpu_polls_until_landing(monkeypatch):
    vm = _FakeVM()
    _executor(
        monkeypatch,
        [
            [_irq_line(15, [0, 0, 0])],  # not yet
            [_irq_line(15, [0, 1, 0])],  # landed on vcpu1
        ],
    )

    irq_test._expect_irq_on_vcpu(
        vm, object(), domu_id=1, vcpu=1, hwirq=15, timeout=5, count_before=0
    )

    assert vm.injected == [15]


def test_expect_irq_on_vcpu_counts_growth_from_baseline_not_absolute(monkeypatch):
    vm = _FakeVM()
    # vcpu1 already nonzero at baseline; the new hit is count_before+1, not "> 0".
    _executor(monkeypatch, [[_irq_line(15, [0, 8, 0])]])  # exactly one new hit

    irq_test._expect_irq_on_vcpu(
        vm, object(), domu_id=1, vcpu=1, hwirq=15, timeout=5, count_before=7
    )

    assert vm.injected == [15]


def test_expect_irq_on_vcpu_raises_when_never_reaches_vcpu(monkeypatch):
    vm = _FakeVM()
    # vcpu1's counter never moves off its baseline, so the target is never hit.
    _executor(monkeypatch, [[_irq_line(15, [3, 0, 7])]])

    with pytest.raises(RuntimeError, match="did not trigger exactly once on vcpu1"):
        irq_test._expect_irq_on_vcpu(
            vm, object(), domu_id=1, vcpu=1, hwirq=15, timeout=-1, count_before=0
        )

    assert vm.injected == [15]


# ---- IrqTest._validate ----


def _machine(make_domu, domus):
    return MachineConfig(
        name="m",
        pcpu=4,
        memory=2048,
        domus=domus,
        binaries=None,
        devices=[_parse_device(d) for d in DEVICES],
        interrupt_controller="aplic-imsic",
        aia_guests=7,
        mmu_type="sv48",
        xen_bootargs="",
    )


def test_validate_accepts_well_formed_maps(make_domu):
    machine = _machine(make_domu, [make_domu(vcpu=2)])
    with mock.patch.object(irq_test.dt, "irq_from_dts", return_value={15, 16}):
        # No raise == accepted.
        irq_test.IrqTest._validate("test", machine, [{15: 0, 16: 1}])


def test_validate_map_count_mismatch_raises(make_domu):
    # One map supplied for a two-DomU machine.
    machine = _machine(make_domu, [make_domu(), make_domu()])
    with pytest.raises(ValueError, match="counts must match"):
        irq_test.IrqTest._validate("test", machine, [{15: 0}])


def test_validate_empty_map_raises(make_domu):
    machine = _machine(make_domu, [make_domu()])
    with pytest.raises(ValueError, match="empty vcpu_irq_map"):
        irq_test.IrqTest._validate("test", machine, [{}])


def test_validate_vcpu_out_of_range_raises(make_domu):
    machine = _machine(make_domu, [make_domu(vcpu=2)])
    with mock.patch.object(irq_test.dt, "irq_from_dts", return_value={15}):
        with pytest.raises(ValueError, match="out of range"):
            irq_test.IrqTest._validate("test", machine, [{15: 2}])


def test_validate_unowned_irq_raises(make_domu):
    machine = _machine(make_domu, [make_domu(vcpu=2)])
    # The .dts only owns 15/16; mapping irq 99 must be refused.
    with mock.patch.object(irq_test.dt, "irq_from_dts", return_value={15, 16}):
        with pytest.raises(ValueError, match="99"):
            irq_test.IrqTest._validate("test", machine, [{15: 0, 99: 1}])


def test_validate_shared_irq_across_domus_raises(make_domu):
    machine = _machine(make_domu, [make_domu(), make_domu()])
    with mock.patch.object(irq_test.dt, "irq_from_dts", return_value={15}):
        with pytest.raises(ValueError, match="unique across DomUs"):
            irq_test.IrqTest._validate("test", machine, [{15: 0}, {15: 0}])


# ---- IrqTest._from_yaml ----


def test_from_yaml_builds_bound_instance(make_domu):
    machine = _machine(make_domu, [make_domu(vcpu=2)])
    test_dict = {"machine": "box", "vcpu_irq_map": [{15: 0, 16: 1}]}
    # Mock the shared YAML plumbing so the test exercises only the build logic.
    with (
        mock.patch.object(irq_test.IrqTest, "_load_yaml", return_value={}),
        mock.patch.object(
            irq_test.IrqTest, "_load_test", return_value=(test_dict, machine)
        ),
        mock.patch.object(irq_test.dt, "irq_from_dts", return_value={15, 16}),
    ):
        test = irq_test.IrqTest._from_yaml("irq-test.yaml", "c")

    assert test.name == "c"
    assert test.type_id == "irq-test"
    assert test.machine is machine
    # The "15"/"16" YAML keys are coerced to int.
    assert test.vcpu_irq_maps == [{15: 0, 16: 1}]


def test_from_config_rejects_json():
    # IrqTest has no JSON parser; an unimplemented known format must raise.
    with pytest.raises(NotImplementedError, match="no JSON parser"):
        irq_test.IrqTest.from_config("whatever", "irq_test.json")


def test_from_config_rejects_unknown_format():
    with pytest.raises(ValueError, match="unsupported config format"):
        irq_test.IrqTest.from_config("whatever", "irq_test.toml")
