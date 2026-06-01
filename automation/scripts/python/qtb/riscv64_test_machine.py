# SPDX-License-Identifier: GPL-2.0-only
from __future__ import annotations
from typing import Sequence
from config import DomuConfig, TestConfig
from host_dtb import build_device_trees
from qemu.qtb import QtbMachine


class RiscvTestMachine(QtbMachine):
    arch_name = "riscv64"
    gdb_arch = "riscv:rv64"

    def __init__(self, test_conf: TestConfig, *, memory: int, cpus: int,
                 mirror_console: bool, timeout: float) -> None:
        self.test_conf = test_conf
        super().__init__(memory=memory, cpus=cpus,
                         mirror_console=mirror_console, timeout=timeout)

    @classmethod
    def from_testconfig(cls, test_conf: TestConfig) -> "RiscvTestMachine":
        # Compile the DomU and Xen host device trees once, up front.
        build_device_trees(test_conf)
        return cls(
            test_conf,
            memory=test_conf.memory,
            cpus=test_conf.pcpu,
            mirror_console=test_conf.mirror_console,
            timeout=test_conf.timeout,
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
        args = [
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
            "-dtb",
            tc.host_fdt,
        ]
        for domu in tc.domus:
            args += self._to_domu_qemu_args(domu)
        return args

    def _resolve_binary(self) -> str:
        return self.test_conf.binaries.qemu
