# TubeNix terminal protocol

## Roles

The Raspberry Pi is the Linux computer and the BBC Micro is the terminal. Linux runs on the Pi's native ARM core. PiTubeDirect's VideoCore VPU1 code performs the timing-sensitive GPIO sampling and presents Tube cycles to the ARM processor through Doorbell 1.

The BBC-side program is a small BBC BASIC terminal client. It does not run Linux, host a filesystem or interpret shell commands.

## BBC-side byte stream

The supplied `terminal.bas` uses the BBC host's Tube R1 registers:

| Register | BBC address | Meaning |
|---|---:|---|
| R1 status | `&FEF8` | Bit 6: BBC may write a byte; bit 7: Pi has a byte ready |
| R1 data | `&FEF9` | Full-duplex byte data |

The BBC program polls R1 status. It writes one keyboard byte to R1 data when bit 6 is set and reads one output byte from R1 data when bit 7 is set. MODE 7 supplies the initial 40x25 display. Backspace and Escape are handled by the BBC-side client.

## Pi-side bus notifications

PiTubeDirect's VPU1 doorbell firmware publishes Tube bus-cycle notifications in the Doorbell 1 data register. The packed 32-bit notification follows PiTubeDirect's `tube_io_handler()` layout:

| Bits | Meaning |
|---|---|
| 23..16 | Data bus byte |
| 12 | Tube reset asserted |
| 11 | RnW: 1 for read, 0 for write |
| 10..8 | Tube register address |

The Linux driver acknowledges Doorbell 1, reads the published cycle and handles R1 data transfers. The VPU owns the time-critical bus loop; the ARM-side handler only processes the event after the VPU has sampled the bus.

## Linux interface

The kernel module registers `/dev/ttyTUBE0`. It uses the Linux TTY flip buffer for BBC-to-Pi input and a bounded transmit FIFO for Pi-to-BBC output. The usual TTY line discipline provides canonical input, echo, CR/LF conversion and job control for Bash.

The driver models the Tube host-side status registers required for R1 operation. R2-R4 are not exposed as a general-purpose co-processor service API. The implementation is intentionally limited to the terminal's R1 data stream.

## VPU firmware

The VPU1 byte program is derived from PiTubeDirect's `vidcore/tubevc.s` Doorbell 1 implementation and the corresponding firmware array. It is kept as a separate firmware file at:

```
/lib/firmware/tubenux/tubenux-vpu1-doorbell.bin
```

The driver requests it using the Linux firmware loader and invokes the Pi firmware `TAG_LAUNCH_VPU1` property. The launch arguments follow PiTubeDirect's `start_vc_ula()` contract: Tube register address, Pi 4 LED type, delay value, address GPIO mapping, reserved argument and test-pin mask. The VPU entry point is supplied as an ARM physical address; its DMA bus handle is retained separately for coherent-memory management.

The VPU binary remains separate from the GPL-2.0 kernel module. Its source array and the PiTubeDirect GPL-3.0 licence are preserved in `tube/vpu/`.

## Known limits

- The BBC client is a custom terminal program, not a full MOS co-processor client.
- R2-R4 block transfers and the native ARM co-processor SWI service set are not implemented.
- The BBC screen is treated as a 40x25 MODE 7 text terminal. ANSI cursor addressing, colours, alternate character sets and full-screen terminal applications are not supported.
- The PL011 serial console remains available for recovery and kernel diagnostics.
- Correct signalling, timing and keyboard/display operation must still be checked on the physical Pi 4, PiTubeDirect interface and BBC Micro.
