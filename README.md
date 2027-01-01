# TubeNix

TubeNix is an experiment to make a Raspberry Pi 4 the computer and a BBC Micro its keyboard and text terminal, connected through a PiTubeDirect-compatible Tube interface.

Linux runs natively on the Pi's AArch64 CPU. It owns the filesystem, processes, memory, networking and applications. The BBC is intended to use its existing MOS keyboard and display services over the Tube. No new BBC-side sideways ROM is required, and the intended interaction does not require loading a BBC BASIC terminal program.

## Current milestone: ARM64 FIQ capture

The current implementation is a hardware-transport feasibility probe, not a working terminal.

- The existing PiTubeDirect VPU1 bus-sampling firmware is loaded and launched by the `tubenux` platform driver.
- A built-in ARM64 kernel component installs the root FIQ handler using the ARM64 `set_handle_fiq()` interface.
- The boot image requests the Raspberry Pi 4 legacy interrupt controller with `enable_gic=0`, matching the Doorbell 1 FIQ arrangement used by PiTubeDirect on the Pi 4.
- The FIQ handler acknowledges Doorbell 1 and records the VPU's bus-cycle payload in a bounded single-producer/single-consumer ring.
- A normal Linux kernel thread drains that ring. The FIQ does not call TTY routines or perform ordinary Linux work.

This proves compilation and packaging only. It does not yet prove that the firmware has selected the intended controller, that Doorbell 1 reaches the ARM64 FIQ vector, or that the real Tube bus timing is reliable.

When debugfs is mounted, inspect `/sys/kernel/debug/tubenux_fiq` for handler readiness, enable state, event count, consumed count, pending events, overflows and unexpected FIQs. Meaningful event counts require a connected, active PiTubeDirect-compatible interface and BBC Micro.

## Intended architecture

The intended system has four responsibilities:

1. **VPU1** samples the physical Tube bus and notifies the ARM.
2. **ARM64 FIQ** handles the timing-sensitive Tube event path and, in the final implementation, maintains Tube register and FIFO state locally.
3. **Linux kernel integration** transfers higher-level input/output data through bounded queues to normal Linux execution.
4. **Pi-resident co-processor personality and MOS bridge** implement the required parasite startup and MOS keyboard/display services, connected to a normal Linux TTY and login process.

The final Tube implementation must support the documented R1–R4 semantics, including asymmetric R1 buffering, status, reset, processor selection and the appropriate startup exchange. The Linux login will only be enabled after the BBC has selected and reset the TubeNix co-processor.

See [the proposed architecture](docs/PROPOSED_ARCHITECTURE.md) for the complete design, parasite ROM explanation, development stages and reference sources.

## Hardware

The target is a Raspberry Pi 4 (BCM2711), a PiTubeDirect-compatible Tube interface and a BBC Micro. Use the published PiTubeDirect wiring and appropriate voltage-level conversion. Do not connect the BBC Tube bus directly to bare Pi GPIO pins.

The device-tree overlay currently configures the PiTubeDirect GPIO pins. Doorbell 1 is routed through the legacy interrupt controller's core-0 FIQ path rather than represented as the earlier, unverified GIC SPI mapping. The effective boot-time routing still needs to be verified on the physical Pi.

The PL011 serial console and serial login remain enabled for recovery and diagnostics. The BBC terminal is not yet available.

## Repository contents

- `kernel/irqchip/irq-tubenux-fiq.c`: built-in ARM64 root FIQ capture component.
- `kernel/include/linux/tubenux_fiq.h`: interface for enabling FIQ capture and draining the event ring.
- `kernel/drivers/tubenux/tubenux.c`: VPU1 firmware launcher and normal-context FIQ event consumer.
- `tube/vpu/`: PiTubeDirect-derived 612-byte VPU1 firmware source, attribution and licence.
- `scripts/prepare-kernel.sh`: integrates the built-in FIQ component into the pinned Raspberry Pi kernel source tree.
- `tube/tubenux-overlay.dts`: Pi 4 GPIO configuration for the Tube interface.
- `rootfs/`: minimal Debian arm64 root filesystem and serial recovery login.
- `docs/PROPOSED_ARCHITECTURE.md`: high-level target architecture and implementation roadmap.

The PiTubeDirect VPU firmware is GPL-3.0 and is distributed as a separate firmware blob. The new Linux kernel component is an independent GPL-2.0 implementation of the FIQ event capture and must not incorporate incompatible GPL-3.0 source code.

## Build and CI

GitHub Actions is the authoritative cross-build environment. It builds the pinned Raspberry Pi 6.12.y kernel, the built-in FIQ probe, the VPU launcher module, device-tree files and a minimal Debian arm64 SD-card image.

The workflow verifies source integration, kernel configuration, compilation, image packaging and artifact publication. A successful CI run is not evidence of physical Tube operation.

For a local build on an Ubuntu/Debian x86-64 host, install the AArch64 GNU toolchain and the kernel build dependencies, then run:

```sh
make help
make kernel
make modules
python3 scripts/extract-vpu-firmware.py
```

## Boot and current validation

1. Flash the generated image to an SD card.
2. Connect the PiTubeDirect-compatible interface and BBC Micro using suitable level shifting.
3. Boot the Pi. Use the PL011 serial console for Linux access.
4. Mount debugfs and inspect `/sys/kernel/debug/tubenux_fiq` while exercising the Tube bus from the BBC.

The following still require physical validation: effective legacy-controller selection, Doorbell 1 delivery to the ARM64 FIQ handler, event loss under load, Tube timing and electrical behaviour.

## Not implemented yet

- Complete Tube ULA and R1–R4 status/FIFO semantics in the FIQ path.
- BBC co-processor selection and activation lifecycle.
- Parasite startup message and R2/R3/R4 transfers.
- Minimal Native ARM-style MOS service personality for keyboard and screen I/O.
- Linux TTY bridge and Tube login/getty activation.
- End-to-end BBC Micro login and interactive Linux shell.

The current image is therefore a Linux boot and FIQ capture prototype, not a usable BBC terminal system.