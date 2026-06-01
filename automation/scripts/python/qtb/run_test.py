#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Config-driven runner for the qtb riscv64 dom0less tests.

Loads a config.yaml, builds the RiscvTestMachine for one named test
case, boots it under QEMU/TCG and asserts the DomU console reports
success. Mirrors the *_aplic-msic-test cases of
automation/scripts/qemu-smoke-riscv64.sh, but driven entirely from the
YAML config instead of the shell here-doc.

Usage:
    ./run_test.py --list
    ./run_test.py --test qemu900-dom0less-1smp-1domu-1vcpu-aplic-msic-test
"""

from __future__ import annotations

import argparse
import sys
from typing import Optional, Sequence

# pylint: disable=import-error,no-name-in-module
from config import Config, TestConfig
from riscv64_test_machine import RiscvTestMachine

# DomU console markers, matching qemu-smoke-riscv64.sh: success is
# "AIA IS OK" on domu1.serial. serial0 is the Xen hypervisor console;
# serial1 is the DomU1 console we watch.
HELLO = b"Hello RISC-V World"
# Printed by rcS_aia once the fakedev-irq driver is armed (request_irq
# done); the host injects the APLIC lines during the guest's wait window.
READY = b"AIA is READY"
PASS = b"AIA IS OK"
FAIL = b"NOT OK"
XEN_CONSOLE_INDEX = 0
DOMU1_CONSOLE_INDEX = 1


def run_test(tc: TestConfig, *, console_index: int = DOMU1_CONSOLE_INDEX) -> None:
    """Boot `tc` and raise unless the DomU prints the success marker."""
    vm = RiscvTestMachine.from_testconfig(tc)
    vm.set_console(console_index=console_index)
    with vm:
        vm.launch()
        assert vm.console is not None
        vm.console.expect(HELLO, timeout=tc.timeout)
        if tc.aia_inject is not None:
            # Wait until the guest driver is armed, then inject within its
            # wait window so the APLIC lines are configured before pulsing.
            vm.console.expect(READY, timeout=tc.timeout)
            vm.inject_fakedev_irq()
        index = vm.console.expect([PASS, FAIL], timeout=tc.timeout)
        if index != 0:
            raise RuntimeError(
                f"{tc.name}: DomU printed {FAIL.decode()!r}")


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("-c", "--config", default="config.yaml",
                        help="Path to the YAML config (default %(default)s).")
    parser.add_argument("-t", "--test", help="Name of the test case to run.")
    parser.add_argument("-l", "--list", action="store_true",
                        help="List the test cases in the config and exit.")
    ns = parser.parse_args(argv)

    cfg = Config.from_yaml(ns.config)

    if ns.list or not ns.test:
        for name in cfg.tests:
            print(name)
        return 0

    if ns.test not in cfg.tests:
        print(f"unknown test {ns.test!r}; choose from: "
              f"{', '.join(cfg.tests)}", file=sys.stderr)
        return 2

    tc = cfg.tests[ns.test]
    try:
        run_test(tc)
    except Exception as exc:  # noqa: BLE001 - top-level test reporter
        print(f"FAIL: {exc}", file=sys.stderr, flush=True)
        return 1

    print(f"PASS: {tc.name}", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
