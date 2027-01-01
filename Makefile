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

.PHONY: help deps source kernel config clean

help:
	@echo "TubeNix build targets:"
	@echo "  deps    - show required host build dependencies"
	@echo "  source  - fetch the Raspberry Pi Linux source tree"
	@echo "  config  - configure the Raspberry Pi 4 AArch64 kernel"
	@echo "  kernel  - configure and cross-build the Linux kernel"
	@echo "  clean   - remove generated build and source directories"

deps:
	@command -v $(CROSS_COMPILE)gcc >/dev/null || { echo "Missing cross compiler: $(CROSS_COMPILE)gcc" >&2; exit 1; }
	@command -v make >/dev/null || { echo "Missing make" >&2; exit 1; }
	@command -v git >/dev/null || { echo "Missing git" >&2; exit 1; }
	@command -v bc >/dev/null || { echo "Missing bc" >&2; exit 1; }
	@command -v bison >/dev/null || { echo "Missing bison" >&2; exit 1; }
	@command -v flex >/dev/null || { echo "Missing flex" >&2; exit 1; }
	@command -v perl >/dev/null || { echo "Missing perl" >&2; exit 1; }

# Use a shallow, single-branch clone. A filtered clone without --depth 1 can
# still transfer the entire kernel commit history and stall hosted CI runners.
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
	$(MAKE) -C "$(KERNEL_DIR)" O="$(BUILD_DIR)/kernel" ARCH="$(KERNEL_ARCH)" CROSS_COMPILE="$(CROSS_COMPILE)" -j$(JOBS) Image modules dtbs
	@mkdir -p "$(BUILD_DIR)/artifacts"
	cp "$(BUILD_DIR)/kernel/arch/arm64/boot/Image" "$(BUILD_DIR)/artifacts/Image"
	cp "$(BUILD_DIR)/kernel/.config" "$(BUILD_DIR)/artifacts/kernel.config"
	@echo "Kernel artefacts are in $(BUILD_DIR)/artifacts"

clean:
	rm -rf "$(BUILD_DIR)" "$(SOURCES_DIR)"
