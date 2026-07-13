# SPDX-License-Identifier: GPL-2.0-only
"""QtbMachine for riscv64."""

from __future__ import annotations

from collections.abc import Sequence
from pathlib import Path

from qemu.qtb import QtbMachine

from config import DomuConfig, MachineConfig

MIRROR_CONSOLE_DEFAULT: bool = False  # Multi-consoles mirroring not supporting yet


class RiscvTestMachine(QtbMachine):
    arch_name = "riscv64"
    gdb_arch = "riscv:rv64"

    def __init__(
        self,
        mc: MachineConfig,
        *,
        timeout: int,
        mirror_console: bool = MIRROR_CONSOLE_DEFAULT,
        log_dir: str | None = None,
    ) -> None:
        self.machine_conf = mc
        # Compiled device trees, built at launch (see _machine_args). Derived
        # artifacts owned by the machine, not part of the (immutable) config.
        self._trees: DeviceTreesBlob | None = None
        self._irqchip_path: str | None = None
        super().__init__(
            memory=mc.memory,
            cpus=mc.pcpu,
            mirror_console=mirror_console,
            timeout=timeout,
            num_extra_consoles=len(mc.domus),
            log_dir=log_dir,
        )

    @staticmethod
    def _to_domu_qemu_args(domu_conf: DomuConfig) -> Sequence[str]:
        """QEMU loader args for one DomU."""
        return [
            "-device",
            f"loader,file={domu_conf.kernel.path},addr=0x{domu_conf.kernel.addr:x}",
            "-device",
            f"loader,file={domu_conf.initrd.path},addr=0x{domu_conf.initrd.addr:x}",
            "-device",
            f"loader,file={domu_conf.dt.dtb},addr=0x{domu_conf.dt.addr:x}",
        ]

    def _machine_args(self, memory: int, cpus: int) -> Sequence[str]:
        machine = self.machine_conf
        machine_opt = "virt,aclint=off"
        # PLIC is QEMU virt's default irqchip; "aia=" only applies when AIA is
        # actually in use.
        if machine.interrupt_controller == "aplic-imsic":
            machine_opt += (
                f",aia={machine.interrupt_controller},"
                f"aia-guests={machine.aia_guests}"
            )
        args = [
            "-dtb",
            str(machine.dt.dtb),
            "-M",
            machine_opt,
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
            str(machine.binaries.firmware),
            "-kernel",
            str(machine.binaries.xen),
        ]
        for domu in machine.domus:
            args += self._to_domu_qemu_args(domu)
        return args

    def _resolve_binary(self) -> str:
        return str(self.machine_conf.binaries.qemu)

    def _resolve_irqchip_path(self) -> str:
        """Locate the QOM path of the irqchip whose input lines carry device IRQs.

        aplic-imsic: the S-mode riscv.aplic (mmode == false).
        PLIC: the single riscv.plic, which serves both privilege levels.
        """
        if self._irqchip_path is not None:
            return self._irqchip_path

        imsic = self.machine_conf.interrupt_controller == "aplic-imsic"
        qom_type = "aplic" if imsic else "plic"
        entries = self.qmp("qom-list", path="/machine/unattached")["return"]
        for entry in entries:
            if qom_type not in entry.get("type", ""):
                continue
            path = "/machine/unattached/" + entry["name"]
            # The M-mode APLIC has mmode=True; skip it, device IRQs land on S.
            if imsic and self.qmp("qom-get", path=path, property="mmode")["return"]:
                continue

            self._irqchip_path = path
            return path

        raise RuntimeError(f"could not locate {qom_type} under /machine/unattached")

    def inject_irq(self, irq: int) -> None:
        """Pulse one irq input line from the host over qtest."""
        self.qtest.set_irq_in(self._resolve_irqchip_path(), irq=irq, level=1)
