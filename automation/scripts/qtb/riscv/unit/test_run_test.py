# SPDX-License-Identifier: GPL-2.0-only
"""Unit tests for the test-type config IO (IrqTest.list_tests/from_config)."""

from __future__ import annotations

import pytest

from irq_test import IrqTest


def test_list_tests_reads_the_type_yaml():
    names = IrqTest.list_tests("irq_test/irq-test.yaml")
    assert "dom0less-4smp-2domu-2vcpu-aplic-imsic-null" in names


def test_from_config_unknown_test_raises():
    with pytest.raises(ValueError, match="unknown test 'nope'"):
        IrqTest.from_config("nope", "irq_test/irq-test.yaml")
