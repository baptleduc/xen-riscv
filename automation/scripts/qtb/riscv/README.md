qtb riscv64 test framework
==========================

A small framework that boots Xen under QEMU on riscv64 and drives guests to a
pass/fail verdict automatically from their console output.

It is built on QEMU's qtb (QEMU Test Bench) Python package, which gives
programmatic control of a QEMU process over QMP and qtest, plus access to the
guest consoles.

What it does
------------

1. Reads a machine description (what to boot: cpus, memory, DomUs, interrupt
   controller) and a test description (what to assert).
2. Generates the device trees (host + per-DomU).
3. Launches QEMU with Xen, the firmware, and the DomU images wired in.
4. Talks to each DomU over its own console, optionally injects interrupts from
   the host side over qtest, and checks the guest's reaction.

Core concepts
-------------

- Machine: test-agnostic description of what to boot. Reusable across test
  types. `config.yaml` -> `MachineConfig`.
- Test type: a `RiscvQtbTest` subclass implementing the logic of a kind of test
  (e.g. `irq-test`). Identified by `type_id`. See `irq_test/`.
- Test: one named, runnable instance of a type: a machine plus the type's
  parameters. Lives in the type's `<type>.yaml`.

A test type owns a config file describing its tests, each test names a machine
from the shared catalog (`config.yaml`) and layers its own parameters on top.

Diagram
-------

See qtb-framework.excalidraw.svg.

![qtb framework](qtb-framework.excalidraw.svg)

Layout
------

```
run_test.py              CLI entry point (<type> run | list)
qtb_test.py              RiscvQtbTest ABC + type registry + console helpers
config.py                Machine catalog parser -> MachineConfig
xen_dt.py                Generates the host + DomU device trees from Jinja2 templates
dt.py                    Compile .dts -> .dtb with dtc (prebuilt .dtb passes through)
blob.py                  Blob: a loadable image (path + load address)
paths.py                 Path resolution (BASE_DIR-relative) + scratch temp dir
riscv64_test_machine.py  RiscvTestMachine: assembles the QEMU command line, qtest helpers

config.yaml              The machine catalog (shared across test types)
dts/                     Jinja2 device-tree templates (host, DomU, common)

irq_test/                The irq-test type
  __init__.py            Re-exports IrqTest so importing the package registers it
  irq_test.py            IrqTest implementation
  irq-test.yaml          Its tests

unit/                    pytest unit tests of the framework logic itself
```

How a type is selected
----------------------

The test type is the first positional argument (`run_test.py irq-test run ...`).
Types register themselves: defining a non-abstract `RiscvQtbTest` subclass with
a `type_id` adds it to the test registry automatically.

Each type declares a default `config_file`; `-c/--config` overrides it.

CLI usage
---------

```
# List every test the type defines in its config:
./run_test.py irq-test list

# Run one test (drives it to PASS/FAIL, exit 0/1):
./run_test.py irq-test run dom0less-4smp-2domu-2vcpu-aplic-imsic-null \
    --log-dir qtb-logs

# Use a different config file:
./run_test.py irq-test run <test> -c some/other-config.yaml
```

`--log-dir` (run only) collects the QEMU process log, the qtest log, and each
console as `con<N>.log`. Omit it to write no logs. `-v/--verbose` raises the
log level to debug.

Config files
------------

`config.yaml` is the machine catalog. `binaries:` and DomU kernel/initrd are
build artifacts resolved under `binaries/` (overridable with `$QTB_BINARIES_DIR`);
absolute paths pass through. YAML anchors (`&kernel`, `*aplic_imsic`, `<<:`) keep
shared values in one place.

Optional fields are omitted from an entry when they equal the default, so the
full set of fields lives here rather than in the file.

Machine (each entry under `machines:`):

- `pcpu` (required): host physical cpus.
- `memory` (required): host memory (MB).
- `interrupt_controller` (required): `aplic-imsic` or `plic`.
- `domus` (required): list, one entry per DomU.
- `aia_guests` (aplic-imsic only): VS-level guest interrupt files per hart
  (ignored for plic).
- `mmu_type` (default `sv48`): Xen host MMU type.
- `xen_bootargs` (default `""`): Xen command line.

DomU (each entry under a machine's `domus:`):

- `kernel` (required): `{addr, path}`.
- `initrd` (required): `{addr, path}`.
- `dt` (required): `{addr, devices}`: partial-DT load addr + device keys.
- `vcpu` (required): guest vcpus.
- `mmu_type` (default `sv48`): guest MMU type.
- `bootargs` (default `rw root=/dev/ram console=ttyS0,115200n8`): guest command
  line.

Device (each entry under `devices:`, referenced by a DomU's `dt.devices`):

- `node` (required): DT node name.
- `compatible` (required): DT compatible string.
- `addr` (required): MMIO base.
- `size` (required): MMIO region size.
- `irqs` (required): hwirq numbers.
- `type` (required): IRQ trigger type.
- `clock` (optional): clock-frequency (uarts only).

`<type>.yaml` holds the type's tests logic description. For `irq-test`, each
test names a machine and gives one `vcpu_irq_map` per DomU (in DomU order),
mapping `hwirq -> target vcpu`:

```
machine_catalog: config.yaml    # the catalog to resolve machine names against
tests:
  dom0less-4smp-2domu-2vcpu-aplic-imsic-null:
    machine: dom0less-4smp-2domu-2vcpu-aplic-imsic-null   # a name in config.yaml
    vcpu_irq_map:
      - {15: 0, 16: 1}          # DomU 1: irq15 -> vcpu0, irq16 -> vcpu1
      - {17: 0, 18: 1}          # DomU 2
```

The `irq-test` logic, per DomU: await `READY`, pin each irq's `smp_affinity` to
the mapped vcpu, inject the line from the host over qtest, then assert from
`/proc/interrupts` that exactly one new hit landed on that vcpu and nowhere
else. It validates the maps against the DomU's passthrough `fakedev-irq`
interrupts (`dt.irq_from_dts`) before booting.

Device trees (dts/)
-------------------

Jinja2 templates, generated per machine and compiled with dtc:

- `qemu-host.dts.j2` - the Xen host tree: the host MMU type and one `xen,domain`
  node per DomU (each embedding its DomU DTB's load address and size).
- `qemu-domu.dts.j2` - a DomU partial tree (loaded as the multiboot device-tree
  module), whose `/passthrough` node assigns the DomU's physical devices (e.g.
  `fakedev-irq`) into the guest.
- `qemu-common.dts.j2` - shared fragments included by the above.

Adding a test
-------------

To add a test to an existing type (e.g. `irq-test`):

1. Pick a machine from `config.yaml`, or add a new one under `machines:` (reuse
   an interrupt-controller anchor, e.g. `<<: *aplic_imsic`, and set `pcpu`,
   `domus`, etc — see the field lists above).
2. Add a test entry under `tests:` in the type's `<type>.yaml`, naming that
   machine and supplying the type's own parameters (for `irq-test`, one
   `vcpu_irq_map` per DomU).
3. Run it: `./run_test.py irq-test run <your-test-name>`.

No code change is needed, a test is pure config.

Adding a new test type
----------------------

1. Create `mytype/` with `mytype.py` defining a `RiscvQtbTest` subclass: set
   `type_id`, `description`, and `config_file`, and implement `from_config`,
   `list_tests`, and `run(vm)`.
2. Add `mytype/__init__.py` that does `from mytype.mytype import MyType` so
   importing the package registers the subclass.
3. `import mytype` in `run_test.py` so the type registers on startup.

Unit tests
----------

The `unit/` directory holds pytest tests of the framework's own logic (config
parsing, device-tree rendering, QEMU arg assembly, irq-map validation). They do
not boot QEMU and are independent of the CI smoke tests.

```
python -m pytest unit/
```
