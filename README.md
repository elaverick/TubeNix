# TubeNix

TubeNix is a minimal Linux environment for the Raspberry Pi's native ARM core, using a BBC Micro as its physical terminal through the Tube interface.

The intended user experience is a BBC keyboard and display connected to a Pi running Linux. The Pi owns process execution, memory, storage, networking and the shell. The BBC is the terminal endpoint: keyboard input is delivered to the Pi and text output is displayed by the BBC. This is not a BBC-hosted Linux port and it is not a graphical desktop project.

## Goals

- Boot a small, maintainable Linux kernel on the Raspberry Pi.
- Run a conventional ARM userspace on the Pi, including Bash.
- Use the PiTubeDirect/Tube interface as the console transport for keyboard input and terminal output.
- Keep the BBC-side responsibilities limited to the established Tube client and terminal I/O.
- Provide a reproducible cross-build in GitHub Actions and publish build artefacts for testing on hardware.

## Architecture

```
BBC Micro keyboard
       |
       v
BBC-side Tube terminal client
       |
       | Tube host interface / PiTubeDirect
       v
Raspberry Pi native ARM core
  Linux kernel
    Tube console/input driver
    normal Linux TTY + line discipline
  init / BusyBox tools / Bash
  root filesystem
```

The Linux console should integrate with the normal TTY layer. That keeps shells and ordinary terminal applications unaware of the BBC-specific transport. The Tube transport driver is responsible for moving bytes and reporting input to the kernel; a userspace bridge is acceptable as an early bring-up step, but the intended steady state is a kernel console/input implementation where the interface and hardware access permit it.

## Hardware target

The initial target is the Raspberry Pi 4. Tube connection details, firmware, PiTubeDirect protocol mode, and BBC-side client compatibility must be confirmed against the actual adapter and software revision before claiming hardware support. Do not assume the generic Raspberry Pi UART, GPIO serial console or HDMI console is the Tube interface.

## Development stages

1. **Build foundation:** cross-toolchain, kernel source/configuration, root filesystem construction, CI build and downloadable artefacts.
2. **Boot baseline:** boot Linux on the Pi 4 with a serial diagnostic console so early failures can be diagnosed independently of Tube I/O.
3. **Tube transport:** document and implement the PiTubeDirect host protocol for the selected hardware/software revision.
4. **Linux terminal:** connect Tube input/output to a Linux TTY, with sensible buffering, flow control and error handling.
5. **Shell environment:** start a login shell on the Tube-backed TTY, package Bash and essential utilities, and provide a persistent root filesystem.
6. **Hardware validation:** test boot, keyboard input, terminal output, control characters, editing, sustained output, recovery and clean shutdown on a physical Pi/BBC setup.

Serial output during bring-up is a diagnostic path, not the intended user interface. The target user interface remains the BBC keyboard and screen through the Tube.

## Repository layout

- `kernel/`: Linux kernel configuration and integration patches.
- `rootfs/`: minimal userspace build inputs and init scripts.
- `tube/`: protocol notes, driver and test utilities.
- `scripts/`: reproducible build and packaging helpers.
- `.github/workflows/`: CI validation and cross-build.

## Build

The CI workflow is the authoritative build environment. Locally, install the AArch64 GNU cross-toolchain, GNU make, bc, bison, flex, OpenSSL development headers, and the usual kernel build dependencies, then run:

```sh
make help
make kernel
```

The default cross target is AArch64 for the Raspberry Pi 4. Kernel image and configuration artefacts are emitted under `build/`.

## Status

The repository is at project bootstrap. A successful cross-build proves the reproducible build foundation; it does not prove that the kernel boots on hardware or that the Tube terminal path works. Those require separate hardware milestones and explicit verification.
