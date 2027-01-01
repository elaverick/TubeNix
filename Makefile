SHELL := /bin/bash

# Pin the Raspberry Pi kernel source to a known 6.12.y commit.
KERNEL_VERSION ?= 7c387778acd35e69b71d020d996cd8ddd3c8cdf6
KERNEL_REPO ?= https://github.com/raspberrypi/linux.git
KERNEL_ARCH ?= arm64
CROSS_COMPILE ?= aarch64-linux-gnu-
JOBS ?= 2
BUILD_DIR ?= $(CURDIR)/build
SOURCES_DIR ?= $(CURDIR)/.sources
KERNEL_DIR := $(SOURCES_DIR)/linux
KERNEL_CONFIG := $(CURDIR)/kernel/rpi4_defconfig
TUBENUX_MODULE_DIR := $(CURDIR)/kernel/drivers/tubenux

.PHONY: help deps source prepare-kernel config kernel module modules clean

help:
	@echo "TubeNix build targets:"
	@echo "  deps           - show host build dependencies"
	@echo "  source         - fetch the pinned Raspberry Pi Linux source tree"
	@echo "  prepare-kernel - integrate TubeNix's built-in ARM64 Tube ULA and FIQ handler"
	@echo "  config         - configure the Raspberry Pi 4 AArch64 kernel"
	@echo "  kernel         - build the kernel image, device trees and module headers"
	@echo "  module         - build the TubeNix Native ARM MOS-to-TTY bridge"
	@echo "  modules        - install the TubeNix terminal bridge into build/modules"
	@echo "  clean          - remove generated build and source directories"

deps:
	@command -v $(CROSS_COMPILE)gcc >/dev/null || { echo "Missing cross compiler: $(CROSS_COMPILE)gcc" >&2; exit 1; }
	@command -v make >/dev/null || { echo "Missing make" >&2; exit 1; }
	@command -v git >/dev/null || { echo "Missing git" >&2; exit 1; }
	@command -v bc >/dev/null || { echo "Missing bc" >&2; exit 1; }
	@command -v bison >/dev/null || { echo "Missing bison" >&2; exit 1; }
	@command -v flex >/dev/null || { echo "Missing flex" >&2; exit 1; }
	@command -v perl >/dev/null || { echo "Missing perl" >&2; exit 1; }

# Fetch the exact commit rather than following a moving Raspberry Pi branch.
source: deps
	@mkdir -p "$(SOURCES_DIR)"
	@if [ ! -d "$(KERNEL_DIR)/.git" ]; then \
		git init "$(KERNEL_DIR)"; \
		git -C "$(KERNEL_DIR)" remote add origin "$(KERNEL_REPO)"; \
	fi
	git -C "$(KERNEL_DIR)" fetch --depth 1 origin "$(KERNEL_VERSION)"
	git -C "$(KERNEL_DIR)" checkout --detach FETCH_HEAD

prepare-kernel: source
	bash scripts/prepare-kernel.sh "$(KERNEL_DIR)"

config: prepare-kernel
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
