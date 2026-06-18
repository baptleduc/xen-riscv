<!-- SPDX-License-Identifier: GPL-2.0-only -->
# qtb riscv64 test framework

A small framework that boots Xen under QEMU on riscv64 and drives guests to a
pass/fail verdict automatically via their console output.

It is built on top of QEMU's **qtb** (QEMU Test Bench) Python package, which
gives programmatic control of a QEMU process over **QMP** and **qtest** plus
access to the guest consoles.

## What it does

1. Reads a **machine** description (what to boot: cpus, memory, DomUs,
   interrupt controller) and a **test** description (what to assert).
2. Generates and compiles the device trees (host + per-DomU) with `dtc`.
3. Launches QEMU with Xen, the firmware, and the DomU images wired in.
4. Talks to each DomU over its own console, optionally injects interrupts from
   the host side over qtest, and checks the guest's reaction.

## Core concepts

| Concept | What it is | Where |
| --- | --- | --- |
| **Machine** | Test-agnostic description of *what to boot*. Reusable across test types. | `config.yaml` → `MachineConfig` |
| **Test type** | A `RiscvQtbTest` subclass implementing the *logic* of a kind of test (e.g. `irq-test`). Identified by `type_id`. | `irq_test/` |
| **Test** | One named, runnable instance of a type: a machine + the type's parameters. | the type's `<type>.yaml` |

A test type owns a config file describing its tests; each test names a machine
from the shared catalog (`config.yaml`) and layers its own parameters on top.

## Layout

```
run_test.py              CLI entry point (list / run)
qtb_test.py              RiscvQtbTest ABC + type registry + console helpers
config.py                Machine catalog parser -> MachineConfig
blob.py                  Blob: a loadable image (path + load address)
host_dtb.py              Build the Xen host device tree from a base dts + DomU nodes
fdt.py                   Compile .dts -> .dtb with dtc (prebuilt .dtb passes through)
paths.py                 Path resolution (BASE_DIR-relative) + scratch temp dir
riscv64_test_machine.py  RiscvTestMachine: assembles the QEMU command line, qtest helpers

config.yaml              The machine catalog (shared across test types)
dts/                     Checked-in device-tree sources (host bases + DomU partials)
binaries/                Build artifacts: qemu, firmware, xen, kernel, initrd

irq_test/                The irq-test type
  __init__.py            Re-exports IrqTest so importing the package registers it
  irq_test.py            IrqTest implementation
  irq-test.yaml          Its tests (filename stem == type_id)

unit/                    pytest unit tests of the framework logic itself
```

## How a type is selected

The config filename stem **is** the test type id: `irq_test/irq-test.yaml`
selects the `irq-test` type (`RiscvQtbTest.for_config` does
`for_type(Path(config).stem)`). No `--type` flag — the config names the type.

Types register themselves: defining a non-abstract `RiscvQtbTest` subclass with
a `type_id` adds it to the registry (`__init_subclass__`). `run_test.py` imports
the type packages for that side effect.

## CLI usage

```sh
# List every test the type defines in its config:
./run_test.py list -c irq_test/irq-test.yaml

# Run one test (drives it to PASS/FAIL, exit 0/1):
./run_test.py run -c irq_test/irq-test.yaml \
    dom0less-4smp-2domu-2vcpu-aplic-imsic-null --log-dir qtb-logs
```

`--log-dir` (run only) collects the QEMU process log, the qtest log, and each
console as `con<N>.log`. Omit it to write no logs.

## What happens during a run

1. `for_config` resolves the type from the config filename.
2. `cls.from_config(test, config)` parses the test and builds its
   `MachineConfig` (machine looked up by name in `config.yaml`).
3. `RiscvTestMachine(machine, ...)` wraps the machine.
4. On launch, `_machine_args` calls `host_dtb.build_device_trees`: every DomU
   `fdt` is compiled to `.dtb`, the host tree is rendered (base dts from `dts/`
   with the `@MMU_TYPE@` token and `@DOMAINS@` marker filled in) and compiled,
   and `machine.host_fdt` is set.
5. QEMU boots Xen + the DomUs; the test's `run(vm)` drives the consoles and
   asserts.

### Guest console protocol

- Guests print `READY` once their shell is up (`qtb_test.READY`).
- `run_guest_cmd` frames a command with `; echo __QTB__$?` so it can read the
  command's stdout and exit code back over the console, raising on non-zero.

## Config files

**`config.yaml`** — the machine catalog. `binaries:` and DomU kernel/initrd are
build artifacts under `binaries/`; DomU `fdt` paths are checked-in sources under
`dts/`; absolute paths pass through. YAML anchors (`&kernel`, `*aplic_imsic`,
`<<:`) keep shared values in one place.

**`<type>.yaml`** — the type's tests. For `irq-test`, each test names a machine
and gives one `vcpu_irq_map` per DomU (in DomU order), mapping `hwirq -> target
vcpu`:

```yaml
machine: config.yaml          # the catalog to resolve machine names against
tests:
  dom0less-4smp-2domu-2vcpu-aplic-imsic-null:
    machine: dom0less-4smp-2domu-2vcpu-aplic-imsic-null   # a name in config.yaml
    vcpu_irq_map:
      - {15: 0, 16: 1}        # DomU 1: irq15 -> vcpu0, irq16 -> vcpu1
      - {17: 0, 18: 1}        # DomU 2
```

The `irq-test` logic, per DomU: await `READY`, pin each irq's `smp_affinity` to
the mapped vcpu, inject the line from the host over qtest, then assert from
`/proc/interrupts` that exactly one new hit landed on that vcpu and nowhere
else. It validates the maps against the DomU's passthrough `fakedev-irq`
interrupts (`fdt.aia_irqs_from_dts`) before booting.

## Device trees (`dts/`)

- `host-<pcpu>smp-<ic>.dts` — frozen host base trees, one per (cpu count,
  interrupt controller). `host_dtb.py` fills the `@MMU_TYPE@` token and replaces
  the `@DOMAINS@` marker with a `xen,domain` node per DomU.
- `domu*.dts` — partial DomU trees (loaded as the multiboot device-tree
  module). `domu-template.dts` documents how to add one and how `/passthrough`
  assigns physical devices (e.g. `fakedev-irq`) 1:1 into the guest.

## Adding a new test type

1. Create `mytype/` with `mytype.py` defining a `RiscvQtbTest` subclass:
   set `type_id = "my-type"`, implement `from_config`, `list_tests`, and
   `run(vm)`.
2. Add `mytype/__init__.py` that does `from mytype.mytype import MyType` so
   importing the package registers the subclass.
3. Add `mytype/my-type.yaml` (filename stem must equal `type_id`).
4. `import mytype` in `run_test.py` so the type registers on startup.

## Unit tests

The `unit/` directory holds pytest tests of the framework's own logic (config
parsing, host-dtb rendering, QEMU arg assembly, irq-map validation) — they do
not boot QEMU and are independent of the CI smoke tests.

```sh
python -m pytest unit/
```
