SHELL := /bin/bash

KERNEL_VERSION ?= 6.12.XX
KERNEL_URL ?= https://cdn.kernel.org/pub/linux/kernel/v6.x/linux-$(KERNEL_VERSION).tar.xz
KERNEL_ARCH ?= arm64
CROSS_COMPILE ?= aarch64-linux-gnu-
JOBS ?= 2
BUILD_DIR ?= $(CURDIR)/build
SOURCES_DIR ?= $(CURDIR)/.sources
KERNEL_DIR := $(SOURCES_DIR)/linux-$(KERNEL_VERSION)
KERNEL_TARBALL := $(SOURCES_DIR)/linux-$(KERNEL_VERSION).tar.xz
KERNEL_CONFIG := $(CURDIR)/kernel/rpi4_defconfig

.PHONY: help deps kernel config clean

help:
	@echo "TubeNix build targets:"
	@echo "  deps    - show required host build dependencies"
	@echo "  config  - configure the Raspberry Pi 4 AArch64 kernel"
	@echo "  kernel  - download, configure and cross-build the Linux kernel"
	@echo "  clean   - remove generated build and source directories"

deps:
	@command -v $(CROSS_COMPILE)gcc >/dev/null || { echo "Missing cross compiler: $(CROSS_COMPILE)gcc" >&2; exit 1; }
	@command -v make >/dev/null || { echo "Missing make" >&2; exit 1; }
	@command -v xz >/dev/null || { echo "Missing xz" >&2; exit 1; }
	@echo "Build dependencies found."

$(KERNEL_TARBALL):
	@mkdir -p "$(SOURCES_DIR)"
	curl --fail --location --retry 3 --output "$@.tmp" "$(KERNEL_URL)"
	mv "$@.tmp" "$@"

$(KERNEL_DIR)/.unpacked: $(KERNEL_TARBALL)
	tar -xJf "$<" -C "$(SOURCES_DIR)"
	touch "$@"

config: $(KERNEL_DIR)/.unpacked
	@test -f "$(KERNEL_CONFIG)" || { echo "Missing kernel config: $(KERNEL_CONFIG)" >&2; exit 1; }
	@mkdir -p "$(BUILD_DIR)"
	cp "$(KERNEL_CONFIG)" "$(BUILD_DIR)/.config"
	$(MAKE) -C "$(KERNEL_DIR)" O="$(BUILD_DIR)/kernel" ARCH="$(KERNEL_ARCH)" CROSS_COMPILE="$(CROSS_COMPILE)" bcm2711_defconfig

kernel: deps $(KERNEL_DIR)/.unpacked
	@mkdir -p "$(BUILD_DIR)/kernel"
	@if [ -f "$(KERNEL_CONFIG)" ]; then cp "$(KERNEL_CONFIG)" "$(BUILD_DIR)/kernel/.config"; fi
	$(MAKE) -C "$(KERNEL_DIR)" O="$(BUILD_DIR)/kernel" ARCH="$(KERNEL_ARCH)" CROSS_COMPILE="$(CROSS_COMPILE)" bcm2711_defconfig
	$(MAKE) -C "$(KERNEL_DIR)" O="$(BUILD_DIR)/kernel" ARCH="$(KERNEL_ARCH)" CROSS_COMPILE="$(CROSS_COMPILE)" olddefconfig
	$(MAKE) -C "$(KERNEL_DIR)" O="$(BUILD_DIR)/kernel" ARCH="$(KERNEL_ARCH)" CROSS_COMPILE="$(CROSS_COMPILE)" -j$(JOBS) Image modules dtbs
	@mkdir -p "$(BUILD_DIR)/artifacts"
	cp "$(BUILD_DIR)/kernel/arch/arm64/boot/Image" "$(BUILD_DIR)/artifacts/Image"
	cp "$(BUILD_DIR)/kernel/.config" "$(BUILD_DIR)/artifacts/kernel.config"
	@echo "Kernel artefacts are in $(BUILD_DIR)/artifacts"

clean:
	rm -rf "$(BUILD_DIR)" "$(SOURCES_DIR)"
