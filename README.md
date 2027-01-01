# TubeNix

TubeNix is a small Linux system for the Raspberry Pi 4 that uses a BBC Micro as its keyboard and text terminal over the PiTubeDirect Tube interface.

Linux runs on the Pi's native AArch64 CPU. It owns the filesystem, processes, memory, networking and shell. The BBC Micro supplies keyboard input and displays text output. There is no X11, Wayland, framebuffer desktop or GUI layer; the interactive environment is Bash on a normal Linux TTY.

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

The VideoCore program is the bus-timing component from PiTubeDirect. The Linux TTY driver handles the terminal byte stream on the ARM side. Linux applications use ordinary reads, writes, termios and line discipline; they do not need to know about the Tube.

## Terminal protocol scope

The supplied BBC BASIC client uses the Tube's R1 status and data registers as a simple full-duplex byte stream:

- BBC to Pi: the client writes key bytes to R1 data when R1 status says the host can write.
- Pi to BBC: the client reads R1 data when R1 status says a byte is available.
- The driver exposes the stream as `/dev/ttyTUBE0`, and BusyBox getty starts an interactive Bash login there.

This is a custom terminal client, not an implementation of the full Acorn MOS co-processor service protocol. It does not promise compatibility with arbitrary existing Tube co-processor ROMs, R2-R4 block transfers, or applications that expect the native ARM co-processor's OS SWIs. The target here is a simple Linux command line.

The TTY defaults to a 40-column by 25-row text terminal suitable for BBC Micro MODE 7. The BBC program handles basic character display, backspace and Escape. It does not currently provide a full ANSI terminal emulator, colour, cursor-addressing or advanced full-screen applications.

## Hardware

The initial target is a Raspberry Pi 4 (BCM2711, 64-bit) and a PiTubeDirect-compatible Tube interface/level-shifter connected to a BBC Micro. Use the published PiTubeDirect hardware wiring and voltage-level conversion; do not connect the BBC Tube bus directly to bare Pi GPIO pins.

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

## Boot and use

1. Flash `tubenux-rpi4.img.gz` to an SD card.
2. Fit and connect the PiTubeDirect-compatible interface to the Raspberry Pi 4 and BBC Micro.
3. Boot the BBC and Pi. The Pi's serial console remains available for diagnostics.
4. On the BBC, load and run `tube/terminal.bas` in BBC BASIC (MODE 7).
5. The Tube TTY login starts Bash. Use the keyboard as usual; press Escape in the BBC client to leave the terminal program.

## Status and validation

A successful GitHub Actions build verifies that the kernel, TTY module, device-tree overlay and image package compile and assemble. It does not by itself prove correct electrical operation or interactive performance on a physical BBC Micro/PiTubeDirect setup. That final hardware validation must be performed on the actual Pi 4, Tube interface and BBC before considering the system production-ready.

The project keeps a PL011 serial recovery console specifically so boot and driver failures can be diagnosed without relying on the Tube terminal being operational.
