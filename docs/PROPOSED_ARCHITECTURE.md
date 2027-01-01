# TubeNix architecture and implementation status

**Target:** Raspberry Pi 4 (BCM2711) connected to a BBC Micro through a PiTubeDirect-compatible Tube interface.

**Software baseline:** Linux on the Pi's native AArch64 CPU, built from the pinned Raspberry Pi Linux commit `7c387778acd35e69b71d020d996cd8ddd3c8cdf6`.

**Objective:** The Pi is the computer; the BBC Micro supplies its existing MOS keyboard and display as a simple text terminal. No new BBC sideways ROM, BBC BASIC terminal client, ARM BASIC image, graphical desktop, X11 or Wayland is required.

## Architecture

Linux runs normally on the Pi and owns memory, processes, storage, networking, login and shell. The BBC remains the Tube host and continues using its existing MOS services.

The hardware path is split into three responsibilities:

1. **VPU1 bus sampler.** The PiTubeDirect-derived VPU1 firmware samples the physical Tube interface and raises VideoCore Doorbell 1 with the host bus transaction.
2. **ARM64 root FIQ.** A built-in kernel component services Doorbell 1 and maintains the Tube ULA register/status window in the fast path. It implements the host-side register cycles and bounded R1–R4 queues without calling the scheduler, doing TTY work or allocating memory.
3. **Linux process context.** The platform module launches VPU1, exposes `/dev/ttyTUBE0`, performs the minimal Native ARM startup and MOS character exchange, and bridges data to the normal Linux TTY line discipline. Userspace starts getty and the standard Debian login program only after the TubeNix session is ready.

The current transport is deliberately not a raw event-ring design. FIQ owns the bus-visible state; process-context accessors dispatch state-changing operations to Core 0 and mask FIQ during the short operation. Each terminal transfer carries its session generation, which is checked again inside the FIQ-masked critical section so a byte from an old session cannot cross a reset boundary. Because the FIQ performs no Linux wakeup operation, the session worker uses bounded timed polling.

## Tube and MOS behaviour

The target co-processor identity is Native ARM ID 15 from the pinned PiTubeDirect processor table. The intended BBC sequence is the familiar MOS selection command `*FX 151,230,15`, followed by Ctrl-Break.

After the selection and a completed reset pulse, the parasite side sends a NUL-terminated startup banner through R1 and waits for the BBC MOS acknowledgement on R2. It then provides the character services needed by a plain text console:

- **OS_WriteC:** Linux output is queued through parasite-to-host R1 for the BBC MOS to display.
- **OS_ReadC:** the Pi writes `0x00` to R2, then reads the MOS carry/status byte and the returned character from R2.
- **Escape:** the MOS Escape status is translated to an Escape character; Ctrl-C and canonical line editing are handled by the Linux TTY line discipline.

R1 is asymmetric and has a 24-byte parasite-to-host queue. R2 and R4 are single-byte channels. R3 maintains the documented one- or two-byte mode and its readiness/NMI state. The Linux login TTY is gated by Native ARM selection and the completed reset/startup exchange; deselection or reset hangs up the session.

The BBC host Tube register window is `&FEE0-&FEE7`; the parasite-side window is `&FEF8-&FEFF`. They are distinct and must not be confused.

## Boot image and recovery

The kernel starts from `bcm2711_defconfig` but disables the unused graphical display, virtual console, local input, USB, sound, camera/media, Bluetooth, KVM and optional Btrfs/F2FS/NFS filesystems. It keeps only the Pi boot/firmware, SD/MMC+ext4, GENET Ethernet, PL011 serial, TTY, debug and module paths needed by this text-only system. The image contains a minimal Debian arm64 root filesystem and a PL011 serial recovery shell. The Tube getty invokes Debian's normal `/bin/login`; set the initial root password from the serial recovery shell using `passwd`. The serial console remains available if the Tube interface is not connected or the BBC has not selected co-processor 15.

The boot configuration requests the BCM2711 legacy interrupt controller with `enable_gic=0`, matching the PiTubeDirect RPi4 Doorbell 1 FIQ path. The VPU1 firmware remains a separate 612-byte GPL-3.0 firmware component with its attribution and licence; the independently implemented Linux kernel code is GPL-2.0.

## CI and software validation

GitHub Actions builds the pinned kernel, compiles the device-tree overlay, extracts the VPU1 firmware, builds the external platform module, constructs the Debian arm64 root filesystem, packages a Raspberry Pi 4 SD-card image and publishes the image artifact. CI checks the built-in FIQ exports in `vmlinux`, the required boot/storage/network/serial/TTY config, the absence of the unused subsystems listed above, and the presence of the terminal module and firmware in the packaged image.

A successful cross-build proves that the code compiles and the image packages. It does not prove that the running firmware routes FIQ as expected, that the handler meets BBC bus-cycle timing, or that the physical MOS exchange works.

## Remaining hardware validation

The detailed bring-up procedure and pass criteria are in [HARDWARE_VALIDATION.md](HARDWARE_VALIDATION.md). The following require a real Raspberry Pi 4, the compatible Tube interface and a BBC Micro:

1. Confirm the live device tree and interrupt configuration select the intended BCM2711 legacy controller and deliver Doorbell 1 to the Core 0 ARM64 FIQ vector.
2. Measure worst-case FIQ latency under sustained Tube traffic and heavy Linux CPU, memory and I/O load. Compare the reported `fiq_max_cycles` with `counter_frequency_hz` and the BBC Tube timing budget.
3. Verify host-visible R1–R4 data/status behaviour, FIFO read-ahead, reset and selection against MOS accesses.
4. Confirm the Native ARM startup banner and R2 acknowledgement with the BBC MOS.
5. Exercise the password prompt, login, shell, keyboard input, display output, Escape, Ctrl-C, sustained output, reset, deselection/reselection and recovery.
6. Verify that no bytes are lost or overwritten and that the FIQ path does not interfere with other firmware or Linux interrupt users.

Until these physical tests pass, TubeNix is a software-built experimental terminal implementation, not a hardware-validated system.

## Primary references

- PiTubeDirect source: `https://github.com/hoglet67/PiTubeDirect/tree/a524731f877ad2a6572df248191994abad2f8f2b`
- PiTubeDirect Tube ULA: `src/tube-ula.c`
- PiTubeDirect Native ARM startup: `src/copro-armnative.c`
- PiTubeDirect Native ARM MOS SWIs: `src/tube-swi.c`
- Raspberry Pi Linux: `https://github.com/raspberrypi/linux/tree/7c387778acd35e69b71d020d996cd8ddd3c8cdf6`
- TubeNix protocol notes: `tube/PROTOCOL.md`
