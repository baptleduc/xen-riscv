# ==============================================================================
# Xen RISC-V Build Helper
# ==============================================================================

IMAGE        := trixie-riscv64:debug
BUILD_DIR    := /build

LINUX_HOST   := $(HOME)/Documents/Vates/linux-fork
LINUX_DIR    := $(BUILD_DIR)/linux

# OPENSBI_HOST := $(HOME)/Documents/Vates/opensbi
# OPENSBI_DIR  := $(BUILD_DIR)/opensbi
# OPENSBI      := $(OPENSBI_DIR)/build/platform/generic/firmware/fw_dynamic.bin

KERNEL       := $(LINUX_DIR)/arch/riscv/boot/Image.gz

XEN_HOST     := $(HOME)/Documents/Vates/xen
XEN_DIR      := $(BUILD_DIR)/xen

USER_GROUP   := $(shell id -u):$(shell id -g)

DOCKER := docker run --rm -it \
	-u $(USER_GROUP) \
	-v "$(XEN_HOST)":$(XEN_DIR) \
	-v "$(LINUX_HOST)":$(LINUX_DIR) \
	-e "KERNEL=$(KERNEL)" \

INITRD ?= initrd

VALID_INITRD := initrd initrd-tools
ifneq ($(filter $(INITRD),$(VALID_INITRD)),$(INITRD))
  $(error INITRD must be one of: $(VALID_INITRD) (got '$(INITRD)'))
endif

# ------------------------------------------------------------------------------
# Targets
# ------------------------------------------------------------------------------

.PHONY: help shell gdb gdb-rebuild run run-rebuild debug debug-rebuild

## Show this help message
help:
	@echo "Xen RISC-V Build Helper"
	@echo ""
	@echo "Usage: make <target> [INITRD=initrd|initrd-tools]"
	@echo ""
	@echo "  shell          Open an interactive shell in the build container"
	@echo "  gdb            Attach GDB (TUI) to a running Xen instance"
	@echo "  gdb-rebuild    Rebuild Xen then attach GDB"
	@echo "  run            Boot Xen + dom0 in QEMU"
	@echo "  run-rebuild    Rebuild Xen then boot"
	@echo "  debug          Boot Xen + dom0 in QEMU and wait for GDB connection"
	@echo "  debug-rebuild  Rebuild Xen then boot in GDB-wait mode"
	@echo ""
	@echo "  INITRD=initrd        Minimal initrd (default)"
	@echo "  INITRD=initrd-tools  Initrd with Xen tools included"

## Open an interactive shell in the build container
shell:
	$(DOCKER) -p 1234:1234 $(IMAGE) /bin/bash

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
		/bin/bash -c "make $(INITRD) && make go"

## Rebuild Xen then boot
run-rebuild:
	$(DOCKER) -p 1234:1234 $(IMAGE) \
		/bin/bash -c "make -C xen/xen -j$$(nproc) && make $(INITRD) && make go"

## Boot Xen + dom0 in QEMU and wait for GDB connection
debug:
	$(DOCKER) -p 1234:1234 $(IMAGE) \
		/bin/bash -c "make $(INITRD) && make go-debug"

## Rebuild Xen then boot in GDB-wait mode
debug-rebuild:
	$(DOCKER) -p 1234:1234 $(IMAGE) \
		/bin/bash -c "make build-xen && make $(INITRD) && make go-debug"
