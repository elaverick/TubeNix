# TubeNix

TubeNix is a Linux-on-the-Raspberry-Pi 4 experiment targeting the BBC Micro as its keyboard and text terminal over a PiTubeDirect-compatible Tube interface.

Linux runs on the Pi's native AArch64 CPU. It owns the filesystem, processes, memory, networking and shell. The intended BBC terminal experience is not implemented yet. There is no X11, Wayland, framebuffer desktop or GUI layer.

## System layout

```
BBC Micro
  BBC BASIC terminal client (MODE 7)
  keyboard + 40x25 display
          |
          | Tube R1 data/status
          v
PiTubeDirect interface
  VideoCore VPU1 samples the time-critical Tube bus
  Doorbell 1 reports R1 data-register cycles to ARM
          |
          v
Raspberry Pi 4 (native ARM / AArch64)
  Linux kernel
    tubenux TTY driver
    /dev/ttyTUBE0
  Debian arm64 minimal root filesystem
    BusyBox init/getty
    Bash login shell
```

The VideoCore program is the bus-sampling component from PiTubeDirect. A built-in ARM64 FIQ handler captures Doorbell 1 events into a bounded ring, and a normal Linux kernel thread drains that ring. This is currently a transport feasibility probe, not a complete Tube ULA or terminal implementation.

## Current implementation scope

The supplied BBC BASIC file is retained only as a low-level diagnostic. The current FIQ capture path observes raw Tube bus cycles; it does not yet provide a BBC terminal.

The current kernel does not register `/dev/ttyTUBE0`, and no getty is started on the Tube. A serial getty remains available for recovery and diagnostics.

This is a custom terminal client, not an implementation of the full Acorn MOS co-processor service protocol. It does not promise compatibility with arbitrary existing Tube co-processor ROMs, R2-R4 block transfers, or applications that expect the native ARM co-processor's OS SWIs. The target here is a simple Linux command line.

The target terminal will initially be text-only and suitable for the BBC Micro display. A complete MOS service bridge and terminal transport remain future milestones.

## Hardware

The initial target is a Raspberry Pi 4 (BCM2711, 64-bit) and a PiTubeDirect-compatible Tube interface/level-shifter connected to a BBC Micro. The image sets `enable_gic=0` to request the legacy ARM interrupt controller path used by PiTubeDirect's RPi4 FIQ implementation; the effective routing must be verified on the physical board. Use the published PiTubeDirect hardware wiring and voltage-level conversion; do not connect the BBC Tube bus directly to bare Pi GPIO pins.

The Tube bus sampler uses Raspberry Pi 4 GPIO assignments and the PiTubeDirect VPU1 Doorbell 1 transport. The device-tree overlay reserves the corresponding interrupt and register resources. Keep HDMI and the PL011 serial port enabled as recovery/diagnostic paths during bring-up; the BBC Tube terminal is the intended interactive console.

## Build and artefacts

GitHub Actions is the authoritative cross-build environment. It builds the Raspberry Pi Linux kernel, the TubeNix TTY module, device-tree overlay and a minimal Debian arm64 root filesystem. The packaging stage creates a compressed SD-card image.

The workflow publishes:

- `Image`: AArch64 Raspberry Pi kernel.
- `bcm2711-rpi-4-b.dtb` and `tubenux.dtbo`: Pi 4 device tree and TubeNix overlay.
- `tubenux.ko`: Linux Tube TTY driver.
- `tubenux-rpi4.img.gz`: complete SD-card image, when the image packaging job succeeds.

The VPU1 bus program is built as a separate firmware blob and installed under `/lib/firmware/tubenux/`; it is not linked into the GPL-2.0 kernel module.

## Build locally

On an Ubuntu/Debian x86-64 build host, install the AArch64 GNU toolchain and Linux kernel build dependencies (including `bc`, `bison`, `flex`, OpenSSL headers, ELF headers and ncurses headers). Then:

```sh
make help
make kernel
make modules
python3 scripts/extract-vpu-firmware.py
```

For the full rootfs and SD image packaging workflow, use the same sequence as `.github/workflows/build.yml`; that requires debootstrap, QEMU user emulation, device-tree compiler, dosfstools and parted.

## Boot and inspect the current FIQ probe

1. Flash `tubenux-rpi4.img.gz` to an SD card.
2. Fit and connect the PiTubeDirect-compatible interface to the Raspberry Pi 4 and BBC Micro.
3. Boot the BBC and Pi. The Pi's serial console remains available for diagnostics.
4. Use the serial console for Linux access. The BBC terminal is not yet available.
5. With debugfs mounted, inspect `/sys/kernel/debug/tubenux_fiq` for FIQ handler state, event counts, consumed events and ring overflows. This requires real PiTubeDirect-compatible hardware to generate meaningful events.

## Status and validation

A successful GitHub Actions build verifies that the kernel FIQ probe, VPU launcher, device-tree overlay and image package compile and assemble. It does not prove that the firmware selected the legacy interrupt controller, that Doorbell 1 reaches the ARM64 FIQ vector, or that the Tube bus can operate reliably. Those checks require the physical Pi 4, Tube interface and BBC. The FIQ probe does not yet implement Tube ULA semantics or a working terminal.

The project keeps a PL011 serial recovery console specifically so boot and driver failures can be diagnosed without relying on the Tube terminal being operational.
