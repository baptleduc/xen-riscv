#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Validate Xen RISC-V AIA interrupt routing on QEMU virt.

Python replacement for the
"dom0less-1smp-1domu-1vcpu-aplic-msic-test" case of
automation/scripts/qemu-smoke-riscv64.sh, built on the qemu.qtb SDK.

Xen boots a single dom0less DomU running a BusyBox initrd whose
/init (rcS_aia) triggers a "mchp,fakedev-irq" device wired into the
S-mode APLIC and checks /proc/interrupts. Success is the string
"AIA IS OK" on the DomU console.

Two modes:

  guest-driven (default)
    The guest's rcS_aia writes the fakedev-irq sysfs "trigg" file
    itself. We only watch the DomU console for "AIA IS OK".

  host-driven (--inject-from-host)
    We inject the APLIC input lines directly over qtest with
    set_irq_in once the DomU has booted, then watch for "AIA IS OK".

Serial layout mirrors the shell script: serial0 is the Xen
hypervisor console (smoke.serial there, discarded here) and serial1
is the DomU1 console (domu1.serial there, the one we watch).
"""

import argparse
import sys
from dataclasses import dataclass
from typing import ClassVar, List, Optional, Sequence, Tuple

# qemu.qtb / qemu.machine are sibling packages shipped with QEMU's
# python/ tree; pylint outside an installed venv reports them missing.
# pylint: disable=import-error,no-name-in-module
from qemu.qtb import QtbMachine

# Default DomU load addresses, taken from the *_aplic-msic-test cases
# in qemu-smoke-riscv64.sh. Overridable via the file@addr CLI form.
DEFAULT_DOMU_KERNEL_ADDR = 0x808EF000
DEFAULT_DOMU_RAMDISK_ADDR = 0x90400000
DEFAULT_PFDT_ADDR = 0x48000000

# S-mode APLIC QOM path and the two fakedev-irq input lines wired to
# it (PFDT "interrupts = <15 4 16 4>" for the 1domu case).
DEFAULT_APLIC_PATH = "/machine/riscv.aplic[1]"
DEFAULT_AIA_IRQS = (15, 16)

HELLO = b"Hello RISC-V World"
PASS = b"AIA IS OK"
FAIL = b"NOT OK"


def _parse_load(spec: str, default_addr: int) -> Tuple[str, int]:
    """Split a "file" or "file@addr" CLI value into (path, addr).

    The address may be hex (0x...) or decimal; with no "@addr" the
    supplied default is used.
    """
    if "@" in spec:
        path, _, addr_text = spec.rpartition("@")
        return path, int(addr_text, 0)
    return spec, default_addr


@dataclass
class _AiaConfig:
    """Per-run boot media and IRQ-injection settings from the CLI."""

    bios: str
    xen_kernel: str
    domu_kernel: Tuple[str, int]
    domu_ramdisk: Tuple[str, int]
    pfdt: Tuple[str, int]
    dtb: str
    inject_from_host: bool
    aplic_path: str
    aia_irqs: Sequence[int]


class RiscV64AiaMachine(QtbMachine):
    """QEMU virt machine wired for the RISC-V AIA smoke test."""

    arch_name = "riscv64"
    gdb_arch = "riscv:rv64"
    default_memory = 4096
    default_cpus = 4

    # Stash for the parsed CLI config: QtbMachine.from_argv builds the
    # instance with a fixed (memory, cpus, mirror_console, timeout)
    # signature, so the boot media reaches __init__ via this slot
    # rather than through constructor arguments.
    _pending_config: ClassVar[Optional[_AiaConfig]] = None

    @classmethod
    def _resolve_binary(cls) -> str:
        return "qemu-system-riscv64"

    def __init__(self, *, memory: int, cpus: int,
                 mirror_console: bool, timeout: float) -> None:
        cfg = type(self)._pending_config
        if cfg is None:
            raise RuntimeError(
                "RiscV64AiaMachine must be constructed via from_argv()")
        # Set before super().__init__: it calls self._machine_args(),
        # which reads self.cfg.
        self.cfg = cfg
        super().__init__(memory=memory, cpus=cpus,
                         mirror_console=mirror_console, timeout=timeout)
        # Watch the DomU console (serial1). serial0 is the Xen
        # hypervisor console, left as -serial null and discarded.
        self.set_console(console_index=1)

    def _machine_args(self, memory: int, cpus: int) -> Sequence[str]:
        cfg = self.cfg
        kernel_path, kernel_addr = cfg.domu_kernel
        ramdisk_path, ramdisk_addr = cfg.domu_ramdisk
        pfdt_path, pfdt_addr = cfg.pfdt
        return [
            "-M", "virt,aclint=off,aia=aplic-imsic,aia-guests=7",
            "-cpu", "rv64,svpbmt=on,smstateen=on,sstc=off",
            # QtbMachine strips the inherited "-accel qtest"; supply the
            # real (TCG) accelerator so the guest actually runs.
            "-accel", "tcg",
            "-smp", str(cpus),
            "-m", str(memory),
            "-bios", cfg.bios,
            "-kernel", cfg.xen_kernel,
            "-device", f"loader,file={kernel_path},addr=0x{kernel_addr:x}",
            "-device", f"loader,file={ramdisk_path},addr=0x{ramdisk_addr:x}",
            "-device", f"loader,file={pfdt_path},addr=0x{pfdt_addr:x}",
            "-dtb", cfg.dtb,
        ]

    @classmethod
    def from_argv(cls,  # type: ignore[override]
                  argv: Optional[Sequence[str]] = None) -> "RiscV64AiaMachine":
        """Parse the AIA-specific flags, then launch via QtbMachine.

        The qtb-common flags (--no-mirror, --timeout) are left for
        QtbMachine.from_argv; everything else is consumed here.
        """
        if argv is None:
            argv = sys.argv[1:]

        parser = argparse.ArgumentParser(
            add_help=False, description=__doc__,
            formatter_class=argparse.RawDescriptionHelpFormatter)
        parser.add_argument("--bios", required=True,
                            help="OpenSBI firmware (fw_dynamic).")
        parser.add_argument("--xen-kernel", required=True,
                            help="Xen image passed as -kernel.")
        parser.add_argument(
            "--domu-kernel", required=True,
            help="DomU kernel as 'file' or 'file@addr' "
                 f"(default addr 0x{DEFAULT_DOMU_KERNEL_ADDR:x}).")
        parser.add_argument(
            "--domu-ramdisk", required=True,
            help="DomU ramdisk as 'file' or 'file@addr' "
                 f"(default addr 0x{DEFAULT_DOMU_RAMDISK_ADDR:x}).")
        parser.add_argument(
            "--pfdt", required=True,
            help="Partial FDT as 'file' or 'file@addr' "
                 f"(default addr 0x{DEFAULT_PFDT_ADDR:x}).")
        parser.add_argument("--dtb", required=True,
                            help="Platform device tree blob.")
        parser.add_argument(
            "--inject-from-host", action="store_true",
            help="Drive the APLIC input lines over qtest instead of "
                 "letting the guest trigger fakedev-irq itself.")
        parser.add_argument(
            "--aplic-path", default=DEFAULT_APLIC_PATH,
            help="QOM path of the S-mode APLIC (default %(default)s).")
        parser.add_argument(
            "--aia-irqs", default=",".join(str(i) for i in DEFAULT_AIA_IRQS),
            help="Comma-separated APLIC input lines to pulse in "
                 "--inject-from-host mode (default %(default)s).")
        # -h/--help is intentionally not handled here so the combined
        # qtb flags surface through QtbMachine's parser as well.
        ns, rest = parser.parse_known_args(list(argv))

        cls._pending_config = _AiaConfig(
            bios=ns.bios,
            xen_kernel=ns.xen_kernel,
            domu_kernel=_parse_load(ns.domu_kernel, DEFAULT_DOMU_KERNEL_ADDR),
            domu_ramdisk=_parse_load(ns.domu_ramdisk,
                                     DEFAULT_DOMU_RAMDISK_ADDR),
            pfdt=_parse_load(ns.pfdt, DEFAULT_PFDT_ADDR),
            dtb=ns.dtb,
            inject_from_host=ns.inject_from_host,
            aplic_path=ns.aplic_path,
            aia_irqs=[int(x, 0) for x in ns.aia_irqs.split(",") if x],
        )
        try:
            vm = super().from_argv(default_timeout=120.0, argv=rest)
        finally:
            # The instance captured the config in __init__; drop the
            # stash so a second build cannot inherit it silently.
            cls._pending_config = None
        return vm  # type: ignore[return-value]

    # ---- test body ----

    def run_aia_test(self) -> None:
        """Boot the DomU and assert the AIA path reports success."""
        cfg = self.cfg
        assert self.console is not None

        # Wait for the DomU to come up before touching the APLIC.
        self.console.expect(HELLO, timeout=self.timeout)

        if cfg.inject_from_host:
            for irq in cfg.aia_irqs:
                self.qtest.set_irq_in(cfg.aplic_path, irq=irq, level=1)
                self.qtest.set_irq_in(cfg.aplic_path, irq=irq, level=0)

        index = self.console.expect([PASS, FAIL], timeout=self.timeout)
        if index != 0:
            raise RuntimeError("DomU AIA check failed: guest printed "
                               f"{FAIL.decode()!r}")


def main(argv: Optional[Sequence[str]] = None) -> int:
    vm = RiscV64AiaMachine.from_argv(argv)
    try:
        with vm:
            vm.run_aia_test()
    except Exception as exc:  # noqa: BLE001 - top-level test reporter
        print(f"FAIL: {exc}", file=sys.stderr, flush=True)
        return 1
    print("PASS: AIA IS OK", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
