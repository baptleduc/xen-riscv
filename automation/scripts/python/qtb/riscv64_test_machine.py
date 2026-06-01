from __future__ import annotations
from typing import Sequence
from config import DomuConfig, TestConfig
from qemu.qtb import QtbMachine


class RiscvTestMachine(QtbMachine):
    arch_name = "riscv64"
    gdb_arch = "riscv:rv64"

    test_conf: TestConfig

    @classmethod
    def from_testconfig(cls, test_conf: TestConfig) -> QtbMachine:
        cls.test_conf = test_conf
        return cls(
            memory=test_conf.memory,
            cpus=test_conf.pcpu,
            mirror_console=test_conf.mirror_console,
            timeout=test_conf.timeout,
        )

    @staticmethod
    def _to_domu_qemu_args(domu_conf: DomuConfig) -> Sequence[str]:
        args = [
            "-device",
            f"loader,file={domu_conf.kernel.path},addr=0x{domu_conf.kernel.addr:x}",
            "-device",
            f"loader,file={domu_conf.initrd.path},addr=0x{domu_conf.initrd.addr:x}",
            "-device",
            f"loader,file={domu_conf.fdt.dtb},addr=0x{domu_conf.fdt.addr:x}",
        ]
        return args

    def _machine_args(self, memory: int, cpus: int) -> Sequence[str]:
        tc = self.test_conf
        args = [
            "-M",
            "virt,aclint=off,aia=aplic-imsic,aia-guests=7",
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
            tc.dtb_path,
        ]
        for domu in tc.domus:
            args += self._to_domu_qemu_args(domu)
        return args
