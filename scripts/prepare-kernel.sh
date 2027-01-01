#!/usr/bin/env bash
set -euo pipefail

KERNEL_DIR="${1:-.sources/linux}"
REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"

test -d "$KERNEL_DIR/drivers/irqchip"
test -f "$KERNEL_DIR/drivers/irqchip/Kconfig"
test -f "$KERNEL_DIR/drivers/irqchip/Makefile"

install -m 0644 "$REPO_ROOT/kernel/irqchip/irq-tubenux-fiq.c" \
  "$KERNEL_DIR/drivers/irqchip/irq-tubenux-fiq.c"

if ! grep -q '^config TUBENUX_FIQ$' "$KERNEL_DIR/drivers/irqchip/Kconfig"; then
  cat >> "$KERNEL_DIR/drivers/irqchip/Kconfig" <<'EOF'

config TUBENUX_FIQ
	bool "TubeNix ARM64 FIQ transport probe"
	depends on ARM64 && ARCH_BCM2835
	select IRQ_WORK
	help
	  Install an ARM64 root FIQ handler for the Raspberry Pi 4
	  PiTubeDirect Doorbell 1 source. This is a feasibility probe:
	  it captures VPU bus notifications but does not implement the
	  Tube ULA or the Acorn co-processor protocol.
EOF
fi

if ! grep -q 'irq-tubenux-fiq.o' "$KERNEL_DIR/drivers/irqchip/Makefile"; then
  printf '\nobj-$(CONFIG_TUBENUX_FIQ) += irq-tubenux-fiq.o\n' \
    >> "$KERNEL_DIR/drivers/irqchip/Makefile"
fi

install -D -m 0644 "$REPO_ROOT/kernel/include/linux/tubenux_fiq.h" \
  "$KERNEL_DIR/include/linux/tubenux_fiq.h"

echo "TubeNix ARM64 FIQ probe integrated into $KERNEL_DIR"
