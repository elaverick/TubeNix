SHELL := /bin/bash

# Raspberry Pi's stable 6.12.y branch includes the BCM2711 defconfig.
KERNEL_VERSION ?= rpi-6.12.y
KERNEL_REPO ?= https://github.com/raspberrypi/linux.git
KERNEL_ARCH ?= arm64
CROSS_COMPILE ?= aarch64-linux-gnu-
JOBS ?= 2
BUILD_DIR ?= $(CURDIR)/build
SOURCES_DIR ?= $(CURDIR)/.sources
KERNEL_DIR := $(SOURCES_DIR)/linux
KERNEL_CONFIG := $(CURDIR)/kernel/rpi4_defconfig
TUBENUX_MODULE_DIR := $(CURDIR)/kernel/drivers/tubenux

.PHONY: help deps source config kernel module modules clean

help:
	@echo "TubeNix build targets:"
	@echo "  deps     - show host build dependencies"
	@echo "  source   - fetch the Raspberry Pi Linux source tree"
	@echo "  config   - configure the Raspberry Pi 4 AArch64 kernel"
	@echo "  kernel   - build the kernel image, device trees and module headers"
	@echo "  module   - build the TubeNix PiTubeDirect TTY driver"
	@echo "  modules  - install only the TubeNix module into build/modules"
	@echo "  clean    - remove generated build and source directories"

deps:
	@command -v $(CROSS_COMPILE)gcc >/dev/null || { echo "Missing cross compiler: $(CROSS_COMPILE)gcc" >&2; exit 1; }
	@command -v make >/dev/null || { echo "Missing make" >&2; exit 1; }
	@command -v git >/dev/null || { echo "Missing git" >&2; exit 1; }
	@command -v bc >/dev/null || { echo "Missing bc" >&2; exit 1; }
	@command -v bison >/dev/null || { echo "Missing bison" >&2; exit 1; }
	@command -v flex >/dev/null || { echo "Missing flex" >&2; exit 1; }
	@command -v perl >/dev/null || { echo "Missing perl" >&2; exit 1; }

# Use a shallow, single-branch clone to avoid transferring the kernel history.
source: deps
	@mkdir -p "$(SOURCES_DIR)"
	@if [ ! -d "$(KERNEL_DIR)/.git" ]; then \
		git clone --depth 1 --filter=blob:none --single-branch --branch "$(KERNEL_VERSION)" "$(KERNEL_REPO)" "$(KERNEL_DIR)"; \
	else \
		git -C "$(KERNEL_DIR)" fetch --depth 1 origin "$(KERNEL_VERSION)"; \
		git -C "$(KERNEL_DIR)" checkout --detach FETCH_HEAD; \
	fi

config: source
	@test -f "$(KERNEL_DIR)/arch/arm64/configs/bcm2711_defconfig" || { echo "Selected Raspberry Pi kernel ref has no bcm2711_defconfig" >&2; exit 1; }
	@mkdir -p "$(BUILD_DIR)/kernel"
	$(MAKE) -C "$(KERNEL_DIR)" O="$(BUILD_DIR)/kernel" ARCH="$(KERNEL_ARCH)" CROSS_COMPILE="$(CROSS_COMPILE)" bcm2711_defconfig
	"$(KERNEL_DIR)/scripts/kconfig/merge_config.sh" -m -O "$(BUILD_DIR)/kernel" "$(BUILD_DIR)/kernel/.config" "$(KERNEL_CONFIG)"
	$(MAKE) -C "$(KERNEL_DIR)" O="$(BUILD_DIR)/kernel" ARCH="$(KERNEL_ARCH)" CROSS_COMPILE="$(CROSS_COMPILE)" olddefconfig

kernel: config
	$(MAKE) -C "$(KERNEL_DIR)" O="$(BUILD_DIR)/kernel" ARCH="$(KERNEL_ARCH)" CROSS_COMPILE="$(CROSS_COMPILE)" -j$(JOBS) Image dtbs modules_prepare
	@mkdir -p "$(BUILD_DIR)/artifacts"
	cp "$(BUILD_DIR)/kernel/arch/arm64/boot/Image" "$(BUILD_DIR)/artifacts/Image"
	cp "$(BUILD_DIR)/kernel/arch/arm64/boot/dts/broadcom/bcm2711-rpi-4-b.dtb" "$(BUILD_DIR)/artifacts/bcm2711-rpi-4-b.dtb"
	cp "$(BUILD_DIR)/kernel/.config" "$(BUILD_DIR)/artifacts/kernel.config"
	"$(MAKE)" -s -C "$(KERNEL_DIR)" O="$(BUILD_DIR)/kernel" ARCH="$(KERNEL_ARCH)" CROSS_COMPILE="$(CROSS_COMPILE)" kernelrelease > "$(BUILD_DIR)/kernel.release"
	@echo "Kernel artefacts are in $(BUILD_DIR)/artifacts"

module: kernel
	$(MAKE) -C "$(KERNEL_DIR)" O="$(BUILD_DIR)/kernel" ARCH="$(KERNEL_ARCH)" CROSS_COMPILE="$(CROSS_COMPILE)" KBUILD_MODPOST_WARN=1 M="$(TUBENUX_MODULE_DIR)" modules
	@mkdir -p "$(BUILD_DIR)/artifacts"
	cp "$(TUBENUX_MODULE_DIR)/tubenux.ko" "$(BUILD_DIR)/artifacts/tubenux.ko"

modules: module
	@KREL="$$(cat "$(BUILD_DIR)/kernel.release")"; \
	  DEST="$(BUILD_DIR)/modules/lib/modules/$$KREL/extra"; \
	  mkdir -p "$$DEST"; \
	  cp "$(TUBENUX_MODULE_DIR)/tubenux.ko" "$$DEST/tubenux.ko"; \
	  depmod -b "$(BUILD_DIR)/modules" "$$KREL"
	@echo "TubeNix module installed under $(BUILD_DIR)/modules"

clean:
	rm -rf "$(BUILD_DIR)" "$(SOURCES_DIR)"
