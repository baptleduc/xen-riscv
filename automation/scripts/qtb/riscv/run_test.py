#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Config-driven runner for the qtb riscv64 dom0less tests.

Loads a config.yaml, builds the RiscvTestMachine for one named test
case and boots it under QEMU with the Qtest framework. Each DomU in
the case is driven on its own console: the runner waits for the
rcS_aia banners, injects the fakedev-irq over qtest, and the case
passes only if every DomU prints the success marker. Mirrors the
*_aplic-msic-test cases of automation/scripts/qemu-smoke-riscv64.sh,
but driven entirely from the YAML config instead of the shell
here-doc.

Usage:
    ./run_test.py --list
    ./run_test.py --test qemu900-dom0less-1smp-1domu-1vcpu-aplic-msic-test
"""

from __future__ import annotations

import argparse
import sys
from typing import Optional, Sequence

from config import Config, DomuConfig
from riscv64_test_machine import RiscvTestMachine

LOG_DIR_DEFAULT = "log"

# DomU console markers printed by rcS_aia
HELLO = b"Hello RISC-V World"
READY = b"AIA is READY"
PASS = b"AIA IS OK"
FAIL = b"NOT OK"


def catch_expected_from_domu(
    vm: RiscvTestMachine,
    domu: DomuConfig,
    timeout: int,
    console_index: int,
) -> None:
    """Wait on `domu`'s console and raise unless it prints the success marker.

    The machine must already be launched (consoles only exist after launch).
    """
    domu_cons = vm.get_extra_console(console_index)
    domu_cons.expect(HELLO, timeout)
    domu_cons.expect(READY, timeout)
    vm.inject_fakedev_irq(domu)
    index = domu_cons.expect(PASS, timeout=timeout)
    if index != 0:
        raise RuntimeError(f"DomU printed {FAIL.decode()!r}")


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument(
        "-c",
        "--config",
        default="config.yaml",
        help="Path to the YAML config (default %(default)s).",
    )
    parser.add_argument("-t", "--test", help="Name of the test case to run.")
    parser.add_argument(
        "--binaries-dir",
        default=None,
        metavar="DIR",
        help="Directory holding the build artifacts (qemu/firmware/xen and "
        "the DomU kernel/initrd). Overrides $QTB_BINARIES_DIR; defaults to "
        "the binaries/ dir next to the config.",
    )
    parser.add_argument(
        "-l",
        "--list",
        action="store_true",
        help="List the test cases in the config and exit.",
    )
    parser.add_argument(
        "--log-dir",
        default=None,
        metavar="DIR",
        help="Directory for all logs (QEMU process log, qtest, and "
        "the consoles as con<N>.log). When unset, no logs are "
        "written.",
    )
    ns = parser.parse_args(argv)

    cfg = Config.from_yaml(ns.config, binaries_dir=ns.binaries_dir)

    if ns.list or not ns.test:
        for name in cfg.tests:
            print(name)
        return 0

    if ns.test not in cfg.tests:
        print(
            f"unknown test {ns.test!r}; choose from: {', '.join(cfg.tests)}",
            file=sys.stderr,
        )
        return 2

    tc = cfg.tests[ns.test]
    vm = RiscvTestMachine.from_testconfig(tc, log_dir=ns.log_dir)
    with vm:
        vm.launch()
        # con0 is the base console; extras are con1..conN, so i is the index.
        for i, domu in enumerate(tc.domus, start=1):
            try:
                catch_expected_from_domu(vm, domu, tc.timeout, i)
            except Exception as exc:
                print(f"FAIL: {tc.name}: {exc}", file=sys.stderr, flush=True)
                return 1

    print(f"PASS: {tc.name}", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
