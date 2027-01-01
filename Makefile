SHELL := /bin/bash

# Pin a released upstream kernel version. Override on the make command line
# when intentionally testing another stable series release.
KERNEL_VERSION ?= 6.12.68
KERNEL_URL ?= https://cdn.kernel.org/pub/linux/kernel/v6.x/linux-$(KERNEL_VERSION).tar.xz
KERNEL_ARCH ?= arm64
CROSS_COMPILE ?= aarch64-linux-gnu-
JOBS ?= 2
BUILD_DIR ?= $(CURDIR)/build
SOURCES_DIR ?= $(CURDIR)/.sources
KERNEL_DIR := $(SOURCES_DIR)/linux-$(KERNEL_VERSION)
KERNEL_TARBALL := $(SOURCES_DIR)/linux-$(KERNEL_VERSION).tar.xz
KERNEL_CONFIG := $(CURDIR)/kernel/rpi4_defconfig
MERGE_CONFIG := $(KERNEL_DIR)/scripts/kconfig/merge_config.sh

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
	@command -v bc >/dev/null || { echo "Missing bc" >&2; exit 1; }
	@command -v bison >/dev/null || { echo "Missing bison" >&2; exit 1; }
	@command -v flex >/dev/null || { echo "Missing flex" >&2; exit 1; }
	@command -v perl >/dev/null || { echo "Missing perl" >&2; exit 1; }
	@echo "Build dependencies found."

$(KERNEL_TARBALL):
	@mkdir -p "$(SOURCES_DIR)"
	curl --fail --location --retry 3 --output "$@.tmp" "$(KERNEL_URL)"
	mv "$@.tmp" "$@"

$(KERNEL_DIR)/.unpacked: $(KERNEL_TARBALL)
	tar -xJf "$<" -C "$(SOURCES_DIR)"
	touch "$@"

config: deps $(KERNEL_DIR)/.unpacked
	@mkdir -p "$(BUILD_DIR)/kernel"
	$(MAKE) -C "$(KERNEL_DIR)" O="$(BUILD_DIR)/kernel" ARCH="$(KERNEL_ARCH)" CROSS_COMPILE="$(CROSS_COMPILE)" bcm2711_defconfig
	"$(MERGE_CONFIG)" -m -O "$(BUILD_DIR)/kernel" "$(BUILD_DIR)/kernel/.config" "$(KERNEL_CONFIG)"
	$(MAKE) -C "$(KERNEL_DIR)" O="$(BUILD_DIR)/kernel" ARCH="$(KERNEL_ARCH)" CROSS_COMPILE="$(CROSS_COMPILE)" olddefconfig

kernel: config
	$(MAKE) -C "$(KERNEL_DIR)" O="$(BUILD_DIR)/kernel" ARCH="$(KERNEL_ARCH)" CROSS_COMPILE="$(CROSS_COMPILE)" -j$(JOBS) Image modules dtbs
	@mkdir -p "$(BUILD_DIR)/artifacts"
	cp "$(BUILD_DIR)/kernel/arch/arm64/boot/Image" "$(BUILD_DIR)/artifacts/Image"
	cp "$(BUILD_DIR)/kernel/.config" "$(BUILD_DIR)/artifacts/kernel.config"
	@echo "Kernel artefacts are in $(BUILD_DIR)/artifacts"

clean:
	rm -rf "$(BUILD_DIR)" "$(SOURCES_DIR)"
