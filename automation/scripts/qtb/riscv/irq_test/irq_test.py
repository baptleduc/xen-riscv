# SPDX-License-Identifier: GPL-2.0-only
"""Per-vcpu irq targeting test (`type: irq-test`).

Per DomU, on its own console: await READY, pin each fakedev irq to the vcpu
named in `vcpu_irq_map`, inject the line over qtest, and assert from
/proc/interrupts that the handler ran on that vcpu and no other.

YAML (irq-test.yaml): each test names the machine it boots (tests may share
one) and supplies one vcpu_irq_map per DomU.

    machine_catalog: config.yaml
    tests:
      dom0less-4smp-2domu-2vcpu-aplic-imsic-null:  # test name (run positional)
        machine: dom0less-4smp-2domu-2vcpu-aplic-imsic-null  # from config.yaml
        vcpu_irq_map:                              # one map per DomU, by index
          - {15: 0, 16: 1}
          - {17: 0, 18: 1}

JSON (irq-test.json): not supported yet
"""

from __future__ import annotations

import re
import time
from dataclasses import dataclass
from typing import ClassVar

import pexpect
import yaml

import dt
from paths import resolve_path
from config import MachineConfig
from qtb_test import READY, TIMEOUT_DEFAULT, RiscvQtbTest, run_guest_cmd
from riscv64_test_machine import RiscvTestMachine

TYPE_ID: str = "irq-test"

CONFIG_FILE_DEFAULT: str = "irq_test/irq-test.yaml"
DESCRIPTION_DEFAULT: str = (
    "Pin an IRQ to a target vcpu, inject it over QTB, assert it lands there only"
)
ATTEMPTS_DEFAULT: int = 3

# Poll interval while waiting for an injected irq to land in /proc/interrupts.
_POLL_S = 0.2


@dataclass
class IrqLine:
    linux_irq: int
    per_cpu_count: list[int]
    hwirq: int
    description: str


def _parse_interrupts(text: str) -> list[IrqLine]:
    """Parse the output of `cat /proc/interrupts`."""
    irq_lines: list[IrqLine] = []
    exp = r"^\s*(\d+):\s+((?:\d+\s+)+)(.*)$"
    for line in text.splitlines():
        if "fakedev-irq" in line:
            m = re.match(exp, line)
            if not m:
                raise RuntimeError(f"unparseable /proc/interrupts line: {line!r}")
            linux_irq = int(m.group(1))
            counters = list(map(int, m.group(2).split()))
            # group(3) is "<chip...> <hwirq> <trigger> <actions>"; the chip
            # name may contain spaces (e.g. "RISC-V INTC"), so hwirq
            # is the first bare integer and the chip is everything before it.
            rest = m.group(3).split()
            hwirq_idx = None
            for i, t in enumerate(rest):
                if t.isdigit():
                    hwirq_idx = i
                    break
            if hwirq_idx is None:
                raise RuntimeError(f"no hwirq in /proc/interrupts line: {line!r}")
            hwirq = int(rest[hwirq_idx])
            desc = " ".join(rest[:hwirq_idx])
            irq_lines.append(
                IrqLine(
                    linux_irq=linux_irq,
                    per_cpu_count=counters,
                    hwirq=hwirq,
                    description=desc,
                )
            )

    return irq_lines


def _read_fakedev_interrupts(domu_cons) -> list[IrqLine]:
    output = run_guest_cmd(domu_cons, "cat /proc/interrupts", TIMEOUT_DEFAULT)
    return _parse_interrupts(output)


def _irq_line_for_hwirq(irq_lines: list[IrqLine], hwirq: int) -> IrqLine:
    for line in irq_lines:
        if line.hwirq == hwirq:
            return line
    raise RuntimeError(f"no /proc/interrupts line for hwirq {hwirq}")


def _expect_irq_on_vcpu(
    vm: RiscvTestMachine,
    domu_cons,
    domu_id: int,
    vcpu: int,
    hwirq: int,
    timeout: int,
    count_before: int,
) -> None:
    """Inject `irq` once and assert exactly one new hit lands on `vcpu`.

    Delivery is asynchronous (the guest must be scheduled to take the MSI), so
    inject one edge against the caller-supplied `count_before` counter for the
    target vcpu, then poll until that counter grows by exactly one. A single
    new hit on the pinned vcpu is what proves the smp_affinity pin took effect.
    """
    vm.inject_irq(hwirq)
    deadline = time.monotonic() + timeout

    # Poll loop
    while True:
        line = _irq_line_for_hwirq(_read_fakedev_interrupts(domu_cons), hwirq)
        try:
            count = line.per_cpu_count[vcpu]
        except IndexError as e:
            e.add_note(
                f"d{domu_id}: /proc/interrupts shows only "
                f"{len(line.per_cpu_count)} vcpu(s), target vcpu{vcpu} likely "
                f"failed to boot"
            )
            raise

        if count == count_before + 1:
            return

        if time.monotonic() > deadline:
            break

        time.sleep(_POLL_S)

    # Test failed
    raise RuntimeError(
        f"d{domu_id}: irq {hwirq} did not trigger exactly once on vcpu{vcpu} "
        f"(count_before {count_before}, last {count})"
    )


def _pin_irq_to_vcpu(domu_cons, linux_irq: int, vcpu: int, timeout: int) -> None:
    """Pin the irq to a single vcpu by overwriting smp_affinity with its bit.

    Note: only 1 irq -> 1 vcpu is supported for now. The mask is a single bit,
    so it overwrites any existing affinity
    """
    path = f"/proc/irq/{linux_irq}/smp_affinity"
    mask = 1 << vcpu
    run_guest_cmd(domu_cons, f"echo {mask:x} > {path}", timeout)


class IrqTest(RiscvQtbTest):
    type_id: ClassVar[str] = TYPE_ID
    description: ClassVar[str] = DESCRIPTION_DEFAULT
    config_file: ClassVar[str] = CONFIG_FILE_DEFAULT

    def __init__(self, raw: dict, test_name: str) -> None:
        test, machine = self._load_test(raw, test_name)
        maps = [{int(k): int(v) for k, v in m.items()} for m in test["vcpu_irq_map"]]

        self._validate(test_name, machine, maps)
        self.name = test_name
        self.machine = machine

        self.timeout = int(test.get("timeout", TIMEOUT_DEFAULT))
        if self.timeout < 1:
            raise ValueError("timeout < 1, must be at least 1")

        self.attempts = int(test.get("attempts", ATTEMPTS_DEFAULT))
        if self.attempts < 1:
            raise ValueError("attempts < 1, must be at least 1")

        # One hwirq -> target vcpu map per DomU, in DomU order.
        self.vcpu_irq_maps = maps

    @staticmethod
    def _load_yaml(path) -> dict:
        return yaml.safe_load(resolve_path(path).read_text())

    @classmethod
    def _from_yaml(cls, config_file: str, test_name: str) -> IrqTest:
        raw = cls._load_yaml(config_file)
        return cls(raw, test_name)

    @staticmethod
    def _load_test(raw: dict, test_name: str) -> tuple[dict, MachineConfig]:
        """Read the YAML config: return the named test dict and its machine."""

        if "machine_catalog" not in raw:
            raise KeyError(
                "missing 'machine_catalog' key in config. 'machine_catalog' should be used to point to a catalog of described machines."
            )
        catalog = raw["machine_catalog"]

        tests = raw.get("tests", {})
        if test_name not in tests:
            known = ", ".join(sorted(tests)) or "(none)"
            raise ValueError(f"unknown test {test_name!r}; known tests: {known}")
        test_cfg = tests[test_name]

        if "machine" not in test_cfg:
            raise KeyError(f"missing 'machine' key in {test_cfg}")
        machine = MachineConfig.from_config(catalog, test_cfg["machine"])

        if "vcpu_irq_map" not in test_cfg:
            raise KeyError(
                f"missing 'vcpu_irq_map' key in {test_cfg}. Should be in this format {{<irq_id>: <vcpu_id>,...}}"
            )

        return test_cfg, machine

    @staticmethod
    def _validate(
        name: str, machine: MachineConfig, maps: list[dict[int, int]]
    ) -> None:
        if len(maps) != len(machine.domus):
            raise ValueError(
                f"test {name!r}: {len(maps)} vcpu_irq_map(s) for "
                f"{len(machine.domus)} DomU(s); counts must match"
            )
        # inject_irq() fires a host-level qtest line, so an hwirq shared by two
        # DomUs would make the injection ambiguous. Require irqs disjoint.
        seen: set = set()
        for domu, irq_map in zip(machine.domus, maps):
            if not irq_map:
                raise ValueError(
                    f"test {name!r}: empty vcpu_irq_map; a test must pin at "
                    f"least one irq -> vcpu or it passes vacuously"
                )
            # Every target vcpu must exist on this DomU.
            for hwirq, vcpu in irq_map.items():
                if not 0 <= vcpu < domu.vcpu:
                    raise ValueError(
                        f"test {name!r}: irq {hwirq} targets vcpu {vcpu}, "
                        f"out of range for vcpu={domu.vcpu}"
                    )
            # Every mapped irq must be a fakedev line owned by the DomU's .dts.
            irqs = set(irq_map)
            owned = dt.irq_from_dts(domu.dt.dts)
            unowned = irqs - owned
            if unowned:
                raise ValueError(
                    f"test {name!r}: vcpu_irq_map references irqs "
                    f"{sorted(unowned)} not in {domu.dt.dts}'s fakedev "
                    f"interrupts {sorted(owned)}"
                )
            dup = seen & irqs
            if dup:
                raise ValueError(
                    f"test {name!r}: hwirq(s) {sorted(dup)} mapped by more "
                    f"than one DomU; irqs must be unique across DomUs"
                )
            seen |= irqs

    @staticmethod
    def list_tests(config_file: str) -> list[str]:
        return list(IrqTest._load_yaml(config_file).get("tests", {}))

    def run(self, vm: RiscvTestMachine) -> None:
        # con0 is the base console; extras are con1..conN, so i is the index.
        for i, irq_map in enumerate(self.vcpu_irq_maps, start=1):
            self._run_domu(vm, i, irq_map, self.timeout)

    def _run_domu(
        self,
        vm: RiscvTestMachine,
        console_index: int,
        irq_map: dict[int, int],
        timeout: int,
    ) -> None:
        """Pin each mapped irq to its vcpu, inject it, and verify the landing.

        The machine must already be launched (consoles only exist after
        launch). console_index doubles as the dom0less domid (both 1-based,
        in order).
        """
        domu_cons = vm.get_extra_console(console_index)

        for attempt in range(self.attempts):
            try:
                domu_cons.expect(READY, timeout)
                break
            except pexpect.TIMEOUT:
                if attempt == self.attempts - 1:
                    raise

        # Snapshot before pinning: the pre-inject irq counting reference and
        # the source of each irq's linux_irq number for the smp_affinity path.
        snapshot_lines = _read_fakedev_interrupts(domu_cons)

        # Set IRQ smp_affinity according to vcpu_irq_map.
        for hwirq, vcpu in sorted(irq_map.items()):
            line = _irq_line_for_hwirq(snapshot_lines, hwirq)
            _pin_irq_to_vcpu(domu_cons, line.linux_irq, vcpu, timeout)

        # Test if IRQ triggers on the right vcpu.
        for hwirq, vcpu in sorted(irq_map.items()):
            count_before = _irq_line_for_hwirq(snapshot_lines, hwirq).per_cpu_count[
                vcpu
            ]
            _expect_irq_on_vcpu(
                vm, domu_cons, console_index, vcpu, hwirq, timeout, count_before
            )
