# SPDX-License-Identifier: GPL-2.0-only
"""RiscvTestMachine: assemble QEMU args and boot a qtb riscv64 test case."""

from __future__ import annotations

from typing import Optional, Sequence
from config import DomuConfig, TestConfig
from host_dtb import build_device_trees
from qemu.qtb import QtbMachine

MIRROR_CONSOLE_DEFAULT: bool = False  # Multi-consoles mirroring not supporting yet


class RiscvTestMachine(QtbMachine):
    arch_name = "riscv64"
    gdb_arch = "riscv:rv64"

    def __init__(
        self,
        tc: TestConfig,
        *,
        mirror_console: bool,
        log_dir: Optional[str] = None,
    ) -> None:
        self.test_conf = tc
        self._aplic_s_path: Optional[str] = None
        super().__init__(
            memory=tc.memory,
            cpus=tc.pcpu,
            mirror_console=mirror_console,
            timeout=tc.timeout,
            num_extra_consoles=len(tc.domus),
            log_dir=log_dir,
        )

    @classmethod
    def from_testconfig(
        cls,
        test_conf: TestConfig,
        *,
        mirror_console: bool = MIRROR_CONSOLE_DEFAULT,
        log_dir: Optional[str] = None,
    ) -> "RiscvTestMachine":

        return cls(
            test_conf,
            log_dir=log_dir,
            mirror_console=mirror_console,
        )

    @staticmethod
    def _to_domu_qemu_args(domu_conf: DomuConfig) -> Sequence[str]:
        return [
            "-device",
            f"loader,file={domu_conf.kernel.path},addr=0x{domu_conf.kernel.addr:x}",
            "-device",
            f"loader,file={domu_conf.initrd.path},addr=0x{domu_conf.initrd.addr:x}",
            "-device",
            f"loader,file={domu_conf.fdt.path},addr=0x{domu_conf.fdt.addr:x}",
        ]

    def _machine_args(self, memory: int, cpus: int) -> Sequence[str]:
        tc = self.test_conf
        build_device_trees(tc, self.temp_dir)
        assert tc.host_fdt
        args = [
            "-dtb",
            tc.host_fdt,
            "-M",
            f"virt,aclint=off,aia={tc.interrupt_controller},aia-guests=7",
            "-cpu",
            "rv64,svpbmt=on,smstateen=on,sstc=off",
            # QtbMachine strips the inherited "-accel qtest"; supply the
            # real (TCG) accelerator so the guest actually runs.
            "-accel",
            "tcg",
            "-smp",
            str(cpus),
            "-m",
            str(memory),
            "-bios",
            tc.binaries.firmware,
            "-kernel",
            tc.binaries.xen,
        ]
        for domu in tc.domus:
            args += self._to_domu_qemu_args(domu)
        return args

    def _resolve_binary(self) -> str:
        return self.test_conf.binaries.qemu

    def _resolve_aplic_s_path(self) -> str:
        """Locate the S-mode riscv.aplic QOM path via QMP.

        riscv_aplic_create() builds the APLIC with qdev_new() +
        sysbus_realize_and_unref() and no QOM child name, so it lands at
        /machine/unattached/device[N] rather than a friendly path. Walk
        that container and pick the riscv.aplic with mmode == false (the
        S-mode controller that forwards guest interrupts).
        """
        if self._aplic_s_path is not None:
            return self._aplic_s_path

        entries = self.qmp("qom-list", path="/machine/unattached")["return"]
        for entry in entries:
            if "riscv.aplic" not in entry.get("type", ""):
                continue
            path = "/machine/unattached/" + entry["name"]
            mmode = self.qmp("qom-get", path=path, property="mmode")["return"]
            if not mmode:
                self._aplic_s_path = path
                return path
        raise RuntimeError(
            "could not locate S-mode riscv.aplic under /machine/unattached"
        )

    def inject_fakedev_irq(self, domu: DomuConfig) -> None:
        """Pulse the fakedev-irq input lines from the host over qtest.

        Host equivalent of rcS_aia's `echo 1 > .../trigg`: drive each
        configured APLIC input line high then low so the S-mode APLIC
        latches one edge per line, exactly as the guest-side trigger
        would. Requires test_conf.aia_inject to be set.
        """
        irqs = domu.aia_irqs
        if irqs is None:
            raise RuntimeError(
                "inject_fakedev_irq() called but test has no aia_inject config"
            )
        aplic_path = self._resolve_aplic_s_path()
        for irq in irqs:
            self.qtest.set_irq_in(aplic_path, irq=irq, level=1)
            self.qtest.set_irq_in(aplic_path, irq=irq, level=0)
