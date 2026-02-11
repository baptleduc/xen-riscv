nproc ?= $(shell nproc)

KERNEL?=$(BINARIES_DIR)/Image.gz
QEMU?=$(BINARIES_DIR)/qemu-system-riscv64
OPENSBI?=$(BINARIES_DIR)/opensbi-riscv64-generic-fw_dynamic.bin
INITRD?=$(BINARIES_DIR)/initrd.img
XEN_BIN?=$(XEN_ROOT)/xen/xen

INITRD_STAMP := /.stamp_initrd_with_tools

.PHONY: all clean initrd-tools dist-tools dist-xen dist build-tools build-xen build go

# Dist Targets build and install inside the `/dist` directory of the Xen source tree.
dist-tools:
	$(MAKE) -C $(XEN_ROOT) -j$(nproc) dist-tools

dist-xen:
	$(MAKE) -C $(XEN_ROOT) -j$(nproc) dist-xen

dist: dist-tools dist-xen

$(INITRD_STAMP): 
	touch $(INITRD_STAMP)

initrd : $(INITRD_STAMP)
	echo "Building initrd image"
	printf '%s\n' \
	'#!/bin/sh' \
	'echo "Hello RISC-V World!"' \
	'mount -t proc proc /proc' \
	'mount -t sysfs sysfs /sys' \
	'exec /bin/sh' \
	> $(RCS_FILE) && \
	chmod +x $(RCS_FILE)
	mkdir -p $(INITRD_DIR)/etc/init.d
	cp $(RCS_FILE) $(INITRD_DIR)/etc/init.d/
	mkdir -p $(INITRD_DIR)/proc
	mkdir -p $(INITRD_DIR)/sys
	genext2fs -b 6500 -N 1024 -U -d $(INITRD_DIR)/ $(INITRD)

initrd-tools: dist-tools
	echo "Building initrd with tools image"
	cp -r $(XEN_ROOT)/dist/* $(INITRD_DIR)/dist/
	mv $(INITRD_DIR)/dist/install/usr/local/lib/* $(INITRD_DIR)/lib/
	printf '%s\n' \
	'#!/bin/sh' \
	'echo "Hello RISC-V World!"' \
	'mount -t proc proc /proc' \
	'mount -t sysfs sysfs /sys' \
	'exec /bin/sh' \
	> $(RCS_FILE) && \
	chmod +x $(RCS_FILE)
	mkdir -p $(INITRD_DIR)/etc/init.d
	cp $(RCS_FILE) $(INITRD_DIR)/etc/init.d/
	mkdir -p $(INITRD_DIR)/proc
	mkdir -p $(INITRD_DIR)/sys
	genext2fs -b 200000 -N 1024 -U -d $(INITRD_DIR)/ $(INITRD)
	
# Build targets
build-tools:
	$(MAKE) -C $(XEN_ROOT) -j$(nproc) build-tools

build-xen:
	$(MAKE) -C $(XEN_ROOT) -j$(nproc) build-xen

build: build-tools build-xen


go: $(INITRD) $(KERNEL) $(QEMU) $(OPENSBI)
	bash ./generate_dtb.sh dom0-test $(BINARIES_DIR) $(OPENSBI) $(QEMU) $(XEN_BIN) $(KERNEL) $(INITRD)
	$(QEMU) -M virt -bios $(OPENSBI) -smp 1 -nographic -m 2g -kernel $(XEN_BIN) -device loader,file=$(KERNEL),addr=0x808ef000 -device loader,file=$(INITRD),addr=0x90400000 -dtb $(BINARIES_DIR)/dom0-qemu-virt.dtb