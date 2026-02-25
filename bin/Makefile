# ==============================================================================
# Xen RISC-V Build Helper
# ==============================================================================

LINUX_ROOT  := $(HOME)/Documents/Vates/linux-fork
KERNEL      := $(LINUX_ROOT)/arch/riscv/boot/Image.gz
XEN_ROOT    := $(HOME)/Documents/Vates/xen
IMAGE       := trixie-riscv64:debug

USER_GROUP  := $(shell id -u):$(shell id -g)

DOCKER := docker run --rm -it \
	-u $(USER_GROUP) \
	-v "$(XEN_ROOT)":/build/xen \
	-v "$(LINUX_ROOT)":/build/linux

# ------------------------------------------------------------------------------
# Targets
# ------------------------------------------------------------------------------

.PHONY: help gdb gdb-rebuild run run-rebuild debug debug-rebuild

## Show this help message
help:
	@echo "Xen RISC-V Build Helper"
	@echo ""
	@echo "Usage: make <target>"
	@echo ""
	@echo "  gdb            Attach GDB (TUI) to a running Xen instance"
	@echo "  gdb-rebuild    Rebuild Xen then attach GDB"
	@echo "  run            Boot Xen + dom0 in QEMU"
	@echo "  run-rebuild    Rebuild Xen then boot"
	@echo "  debug          Boot Xen + dom0 in QEMU and wait for GDB connection"
	@echo "  debug-rebuild  Rebuild Xen then boot in GDB-wait mode"

## Attach GDB (TUI) to a running Xen instance
gdb:
	$(DOCKER) --network host $(IMAGE) \
		/bin/bash -c "make gdb GDB_FLAGS=-tui"

## Rebuild Xen then attach GDB
gdb-rebuild:
	$(DOCKER) --network host $(IMAGE) \
		/bin/bash -c "make clean && make build-xen && make gdb GDB_FLAGS=-tui"

## Boot Xen + dom0 in QEMU
run:
	$(DOCKER) -p 1234:1234 $(IMAGE) \
		/bin/bash -c "make initrd && make go"

## Rebuild Xen then boot
run-rebuild:
	$(DOCKER) -p 1234:1234 $(IMAGE) \
		/bin/bash -c "make clean && make build-xen && make initrd && make go"

## Boot Xen + dom0 in QEMU and wait for GDB connection
debug:
	$(DOCKER) -p 1234:1234 $(IMAGE) \
		/bin/bash -c "make initrd && make go-debug"

## Rebuild Xen then boot in GDB-wait mode
debug-rebuild:
	$(DOCKER) -p 1234:1234 $(IMAGE) \
		/bin/bash -c "make clean && make build-xen && make initrd && make go-debug"
