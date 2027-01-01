# TubeNix Tube and terminal protocol

## Roles

The Raspberry Pi 4 runs native AArch64 Linux. The BBC Micro remains the host and supplies its existing MOS keyboard and display. The Pi is presented as a Native ARM Tube co-processor, using the existing PiTubeDirect-compatible interface. No TubeNix sideways ROM or BBC BASIC terminal client is required.

PiTubeDirect source revision `a524731f877ad2a6572df248191994abad2f8f2b` is the reference for the VPU1 bus sampler, Tube ULA behaviour, Native ARM startup and character MOS services. TubeNix's kernel-side register implementation is independently written for Linux and is not copied from the GPL-3.0 PiTubeDirect C implementation.

## BBC and parasite register windows

The BBC host-side Tube register window is `&FEE0-&FEE7`. The parasite-side register window is `&FEF8-&FEFF`. These address windows must not be confused.

The Tube has four data registers, each with associated host and parasite status:

| Channel | Purpose in the terminal bridge |
|---|---|
| R1 | Parasite-to-host text output; also the Native ARM startup banner |
| R2 | Bidirectional control/data channel; used for startup acknowledgement and OS_ReadC request/response |
| R3 | General-purpose Tube channel with one- or two-byte FIFO semantics |
| R4 | General-purpose Tube channel |

R1 is asymmetric and must not be treated as a conventional full-duplex byte stream. TubeNix maintains separate host-to-parasite and parasite-to-host state. The parasite-to-host R1 queue has a bounded depth of 24 bytes; R3 supports its documented one- or two-byte mode. R2 and R4 use single-byte data state. Parasite status bit 6 follows the Tube credit/consumption transitions: R1 clears it only when its 24-byte output queue becomes full; R2 and R4 clear it on a parasite write and restore it when the BBC consumes the byte; R3 clears it when the selected one- or two-byte output packet becomes full and restores it as the BBC consumes data. R3 status bit 7 is maintained separately for its combined NMI/data-ready condition. Status reads must not infer these latches merely from the software FIFO's remaining capacity.

## Bus notifications and FIQ handling

The VPU1 Doorbell 1 notification packs the BBC bus transaction as follows:

| Bits | Meaning |
|---|---|
| 23..16 | Data bus byte |
| 12 | Tube reset asserted (active high in the VPU notification) |
| 11 | RnW: 1 for read, 0 for write |
| 10..8 | Tube register address |

The built-in ARM64 FIQ handler acknowledges Doorbell 1, reads the cycle payload and updates the shared Tube register/status state before returning. It does not call TTY routines, allocate memory, access filesystems, queue irq_work or schedule normal Linux work. The Linux session worker polls the bounded queues in process context (at one-jiffy intervals while waiting for data or queue credit) so the FIQ has no scheduler dependency.

The boot image requests the BCM2711 legacy interrupt controller using `enable_gic=0`. The FIQ basic-pending, enable and disable registers are at controller offsets `0x108`, `0x118` and `0x128`, respectively; Doorbell 1 is bit 3. The last/maximum handler duration is measured in architectural counter cycles and reported with the counter frequency. Runtime routing and the timing margin must be measured on the actual Pi 4; a successful build is not proof of FIQ delivery or timing.

## Selection, reset and Native ARM startup

The reference PiTubeDirect processor table assigns Native ARM co-processor ID 15. TubeNix recognises that selection and remains otherwise inactive.

After selection and a released Tube reset, the Pi sends a NUL-terminated startup banner through R1 and waits for the BBC MOS acknowledgement on R2. A reset or change of co-processor selection ends the current Linux terminal session. A subsequent valid selection/reset sequence starts a new session.

The expected host sequence uses the existing MOS co-processor selection mechanism for ID 15 followed by Ctrl-Break. The user does not load a separate terminal program.

## MOS calls used by the Linux terminal

The terminal bridge only needs the character services relevant to a plain text session:

- **OS_WriteC:** the Linux TTY output byte is placed in parasite-to-host R1 for the BBC MOS to display.
- **OS_ReadC:** the parasite sends command byte `&00` on R2. The BBC MOS responds on R2 with the status/carry byte followed by the character.
- **Escape:** the MOS Escape status is delivered to Linux as an Escape character. Ctrl-C and the other normal terminal signals are handled by Linux's TTY line discipline.

The Linux TTY uses ordinary canonical input, echo and signal processing. The getty waits for the Tube session to become active, then starts Bash. The initial display is plain text; full ANSI cursor addressing and full-screen terminal applications are not prerequisites.

## Linux TTY and recovery

The kernel driver registers `/dev/ttyTUBE0`. Input is published to the TTY flip buffer. Output is placed in a bounded parasite-to-host queue, with backpressure while the BBC consumes bytes. The TTY device is registered at boot but opening it blocks until co-processor selection and the startup exchange complete. Deselect/reset hangs up the active session.

A PL011 serial login remains available for recovery and diagnostics independently of the BBC terminal.

## VPU1 firmware

The 612-byte VPU1 binary is extracted from the attributed source array at `tube/vpu/tubenux_vpu1_firmware.h` and installed at:

```
/lib/firmware/tubenux/tubenux-vpu1-doorbell.bin
```

The driver loads it using the Linux firmware loader and invokes the Raspberry Pi firmware `TAG_LAUNCH_VPU1` property. The launch parameters follow the PiTubeDirect `start_vc_ula()` contract: the VPU entry point, Tube register address, Pi 4 LED type, delay, address GPIO mapping, reserved argument and test-pin mask. The firmware remains a separate GPL-3.0 component with its attribution and licence.

## Current limits and validation

This implementation is intended to provide the text-terminal path only. It does not emulate the entire Native ARM execution environment, provide ARM BASIC or implement every MOS SWI. Tube R1-R4 register state is maintained, but the correctness of all edge cases and the precise hardware timing must be validated against the real BBC MOS and Tube interface.

Required physical tests include controller selection, Doorbell 1 delivery, worst-case FIQ latency, reset and processor selection, startup acknowledgement, keyboard/display traffic, sustained transfers under Linux load, Escape/Ctrl-C, and recovery after reset or deselection.
