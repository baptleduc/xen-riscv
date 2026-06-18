# SPDX-License-Identifier: GPL-2.0-only
"""irq-test type package.

Importing the package registers IrqTest with RiscvQtbTest (the subclass
registration happens as a side effect of importing the module below).
"""

from irq_test.irq_test import IrqTest
