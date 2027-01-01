# TubeNix

TubeNix makes a Raspberry Pi 4 the computer and a BBC Micro its keyboard and text terminal, connected through a PiTubeDirect-compatible Tube interface.

Linux runs natively on the Pi's AArch64 CPU. It owns the filesystem, processes, memory, networking and applications. The BBC continues to use its existing MOS keyboard and display services. No new BBC-side sideways ROM is required, and the user does not load a BBC BASIC terminal client.

## Current software implementation

The repository now contains the core software path for a selection-gated Linux text terminal:

- A built-in ARM64 root FIQ handler receives PiTubeDirect VPU1 Doorbell 1 notifications and updates the Tube register window in the fast path. It does not call the Linux scheduler or queue normal IRQ work; the session worker polls the bounded queues in process context.
- The FIQ component models the host/parasite data and status paths for R1-R4, including the bounded R1 and R3 parasite-to-host queues, reset state and Native ARM processor selection ID 15.
- The VPU1 sampler is loaded and launched by the `tubenux` platform driver.
- The driver registers `/dev/ttyTUBE0` and provides a small Native ARM-style MOS bridge: the parasite startup banner/acknowledgement, OS_ReadC keyboard requests on R2 and character output through R1.
- The Linux TTY line discipline handles canonical input, editing, echo and signal processing. BusyBox getty presents a normal username/password prompt only after the selection and startup handshake completes.
- A PL011 serial recovery shell remains available; set the root password there with `passwd` before the first BBC login.

The intended BBC sequence is to select Native ARM co-processor 15 using the usual MOS selection command and then issue Ctrl-Break. The Linux system boots independently; the BBC login is gated until the co-processor is selected and the startup exchange completes. The terminal then shows a real Linux login prompt rather than automatically opening a root shell.

This is an implementation milestone, not a claim of proven hardware operation. The FIQ path, Tube register timings, MOS handshake and interactive terminal still need to be tested on a physical Pi 4, Tube interface and BBC Micro. A successful cross-build does not prove bus-cycle timing or electrical compatibility.

## Architecture

1. **VPU1** samples the physical Tube bus and raises Doorbell 1.
2. **ARM64 FIQ** acknowledges the event and maintains Tube-facing register/status/FIFO state before returning to the bus.
3. **Linux kernel and process context** provide bounded queues, the session state machine and the TTY bridge.
4. **Linux userspace** runs getty and Bash using the standard TTY line discipline.

The initial terminal scope is plain text. It does not require X11, Wayland, a framebuffer desktop or full ANSI terminal emulation.

See [the architecture and implementation status](docs/PROPOSED_ARCHITECTURE.md), [Tube protocol notes](tube/PROTOCOL.md) and the [Pi 4/BBC hardware validation checklist](docs/HARDWARE_VALIDATION.md).

## Hardware and safety

The target is a Raspberry Pi 4 (BCM2711), a PiTubeDirect-compatible interface and a BBC Micro. Use the established PiTubeDirect wiring and suitable voltage-level conversion. Do not connect the BBC Tube bus directly to bare Pi GPIO pins.

The boot image requests the BCM2711 legacy interrupt controller with `enable_gic=0`, matching the Pi 4 Doorbell 1 FIQ route used by PiTubeDirect. Effective controller selection and FIQ delivery must still be verified at runtime on the target board.

## Repository contents

- `kernel/irqchip/irq-tubenux-fiq.c`: built-in ARM64 FIQ and Tube ULA state machine. Linux-side input/output operations are dispatched to Core 0 and validate the session generation with FIQ masked before touching the register queues.
- `kernel/include/linux/tubenux_fiq.h`: process-context register/queue API and diagnostics.
- `kernel/drivers/tubenux/tubenux.c`: VPU1 launcher, Native ARM startup/MOS session worker and Linux TTY bridge.
- `tube/vpu/`: PiTubeDirect-derived 612-byte VPU1 firmware source, attribution and licence.
- `scripts/prepare-kernel.sh`: integrates the built-in FIQ component into the pinned Raspberry Pi kernel source tree.
- `tube/tubenux-overlay.dts`: Pi 4 GPIO configuration for the Tube interface.
- `rootfs/`: minimal Debian arm64 userspace, gated Tube login and serial recovery.
- `docs/PROPOSED_ARCHITECTURE.md`: the high-level design, remaining validation gates and primary references.

The VPU firmware is GPL-3.0 and is distributed as a separate firmware blob with its source attribution and licence. The Linux kernel component is an independent GPL-2.0 implementation and must not incorporate incompatible GPL-3.0 implementation code.

## Build and CI

GitHub Actions is the authoritative cross-build environment. It builds the pinned Raspberry Pi Linux commit `7c387778acd35e69b71d020d996cd8ddd3c8cdf6` with the text-terminal kernel configuration (no display, local input, USB or multimedia stack), the built-in FIQ component, VPU launcher module, device-tree files and minimal Debian arm64 SD-card image. The workflow checks the built-in FIQ exports and every external-module import against `vmlinux`'s export tables, verifies the module and publishes the flashable image artifact together with a symbol-resolution report.

For a local build on an Ubuntu/Debian x86-64 host, install the AArch64 GNU toolchain and kernel build dependencies, then run:

```sh
make help
make kernel
make modules
python3 scripts/extract-vpu-firmware.py
```

## Hardware validation still required

The following cannot be established by CI alone:

- Confirm that the running firmware selected the BCM2711 legacy interrupt controller and that Doorbell 1 reaches the Core 0 ARM64 root FIQ handler.
- Measure worst-case FIQ service time against BBC Tube bus timing.
- Verify all R1-R4 status, FIFO, read-ahead, reset and selection behaviour with real MOS bus accesses.
- Confirm the Native ARM startup banner and R2 acknowledgement with the BBC MOS.
- Exercise keyboard input, screen output, Bash line editing, Ctrl-C, Escape, reset, deselection/reselection and sustained traffic under Linux load.
- Confirm no lost or overwritten bytes and no interaction with other Linux/firmware interrupt users.

Until the tests in [the hardware validation checklist](docs/HARDWARE_VALIDATION.md) pass on the target hardware, TubeNix should be treated as an experimental software implementation rather than a validated BBC terminal system.
