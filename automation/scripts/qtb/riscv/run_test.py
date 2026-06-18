#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""CLI launcher for the qtb riscv64 dom0less tests.

Use `-c/--config` to specify the config file you want to use.

The filename stem must match the type_id specify by the subclasses (see IrqTest.test_id),
so `irq-test.yaml` should be use to run the `irq-test` type.

Commands:
    list  Print every test the type defines in the config, then exit.
    run   Boot one test's machine under QEMU and drive it to a pass/fail
          verdict.

Usage:
    ./run_test.py list -c irq-test.yaml
    ./run_test.py run -c irq-test.yaml \
        dom0less-4smp-2domu-2vcpu-aplic-imsic-null
"""

from __future__ import annotations

import argparse
import sys
import traceback
from collections.abc import Sequence

# Importing the test-type modules registers their RiscvQtbTest subclasses.
import irq_test  # noqa: F401  (registers IrqTest)
from qtb_test import RiscvQtbTest
from riscv64_test_machine import RiscvTestMachine


def _run_test(test: RiscvQtbTest, log_dir: str | None) -> int:
    """Compile the machine's device trees, boot it, and run the test."""
    vm = RiscvTestMachine(test.machine, log_dir=log_dir)
    try:
        with vm:
            vm.launch()
            test.run(vm)
    except Exception as exc:
        print(
            f"FAIL: {test.name}: {type(exc).__name__}: {exc}",
            file=sys.stderr,
            flush=True,
        )
        traceback.print_exc()
        return 1

    print(f"PASS: {test.name}", flush=True)
    return 0


def main(argv: Sequence[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    common = argparse.ArgumentParser(add_help=False)
    common.add_argument(
        "-c",
        "--config",
        required=True,
        metavar="FILE",
        help="Config file holding the type's tests (.yaml or .json). Its "
        "filename stem names the test type, e.g. irq-test.yaml.",
    )
    sub = parser.add_subparsers(dest="command", required=True)

    sub.add_parser(
        "list", parents=[common], help="List the tests for the test type and exit."
    )

    run = sub.add_parser("run", parents=[common], help="Run one test.")
    run.add_argument(
        "test",
        help="Name of the test to run from the type's config.",
    )
    run.add_argument(
        "--log-dir",
        default=None,
        metavar="DIR",
        help="Directory for all logs (QEMU process log, qtest, and "
        "the consoles as con<N>.log). When unset, no logs are "
        "written.",
    )
    ns = parser.parse_args(argv)

    try:
        cls = RiscvQtbTest.for_config(ns.config)

        if ns.command == "list":
            for name in cls.list_tests(ns.config):
                print(name)
            return 0

        test = cls.from_config(ns.test, ns.config)
    except (RuntimeError, ValueError, FileNotFoundError, KeyError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2

    return _run_test(test, ns.log_dir)


if __name__ == "__main__":
    sys.exit(main())
