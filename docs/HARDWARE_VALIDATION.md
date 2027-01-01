# TubeNix Raspberry Pi 4 hardware validation

**Software baseline:** check out the exact commit used to build the SD image. The kernel, firmware, root filesystem and image are produced by the GitHub Actions run linked from the repository's README.

This checklist is the remaining acceptance gate after CI. A successful cross-build proves that the kernel/module compile and that a bootable image is assembled; it does not prove the physical Tube bus timing or MOS protocol works.

## Hardware and electrical checks

- Raspberry Pi 4 (BCM2711) and a BBC Micro with a compatible PiTubeDirect-style Tube interface.
- Use the established Tube interface and suitable 5 V-to-3.3 V level shifting. Do not connect the BBC Tube bus directly to bare Pi GPIO pins.
- Connect the PL011 serial console for recovery and diagnostics: GND, TX and RX as appropriate for the console adapter, 115200 baud, 8 data bits, no parity, 1 stop bit.
- Use a known-good SD card and a reliable power supply.

## First boot and recovery

1. Flash `tubenux-rpi4.img.gz` from the `tubenux-rpi4-image` workflow artifact.
2. Boot the Pi without the BBC Tube connected first. Confirm that the serial console reaches the TubeNix recovery shell.
3. Set a root password from the serial recovery shell with `passwd`. The serial recovery shell is deliberately an unauthenticated local root console during bring-up; keep the physical serial connection secure.
4. Confirm that the TubeNix module and VPU1 firmware loaded:

   ```sh
   dmesg | grep -i tubenux
   lsmod | grep tubenux
   ```

5. Inspect the FIQ diagnostics:

   ```sh
   tubenux-fiq-status
   cat /sys/kernel/debug/tubenux_fiq
   ```

   Before BBC co-processor selection, expect `handler_ready: 1` and `enabled: 1`, with `native_arm_selected: 0` and `session_ready: 0`. After selecting ID 15 and completing Ctrl-Break, `session_ready` should become `1`. As Tube accesses begin, `events` should increase; `overflows` and `unexpected` should remain at zero during normal operation.

## BBC selection and MOS startup

1. Connect the level-shifted Tube interface and power the BBC.
2. From the BBC MOS, select the Native ARM co-processor using the established command `*FX 151,230,15`.
3. Issue Ctrl-Break.
4. The BBC should display the NUL-terminated TubeNix startup banner and then present a Linux login prompt.
5. Log in with the root password set from the serial recovery shell.

The session should not appear before co-processor 15 is selected and the reset/startup exchange has completed. Reset or deselection should hang up the active Linux terminal session; selecting and resetting again should start a fresh session.

## Terminal behaviour

Run a small set of plain-text tests from the BBC terminal:

- `echo TubeNix` and `printf 'line one\nline two\n'` for output and newline behaviour.
- Type a short command and press Return to verify keyboard input and canonical line editing.
- Use Backspace, Ctrl-C and Escape to verify the basic key and signal path.
- Run repeated output (for example, `yes TubeNix | head -n 100`) to exercise the R1 queue and backpressure.
- Repeat the selection/reset sequence several times and check that no characters from the previous session appear in the next one.

This initial release is a plain-text terminal. Full ANSI cursor addressing, full-screen applications, graphics and an emulated ARM BASIC environment are not acceptance requirements.

## FIQ timing and load

The debugfs status file reports:

- `fiq_last_cycles`: most recent root FIQ handler duration in architectural counter cycles.
- `fiq_max_cycles`: maximum observed duration since boot.
- `counter_frequency_hz`: architectural counter frequency used to convert cycles to time.

Convert the maximum to nanoseconds using:

`fiq_max_cycles * 1,000,000,000 / counter_frequency_hz`

Repeat the measurement while the BBC is performing sustained Tube traffic and while Linux is under CPU, memory and storage load. Compare the measured worst-case latency with the actual Tube interface's timing requirements. Do not infer timing correctness from event counts or from the CI build.

## Acceptance criteria

The hardware milestone is complete only when all of the following are true on the target Pi 4 and BBC Micro:

- The live firmware configuration selects the BCM2711 legacy interrupt controller and Doorbell 1 reaches the Core 0 ARM64 FIQ handler.
- The FIQ timing margin is adequate under sustained traffic and Linux load.
- Processor selection, reset, startup banner and R2 acknowledgement work repeatedly.
- Keyboard input, BBC display output, line editing, Backspace, Ctrl-C and Escape behave correctly.
- R1/R2 traffic remains loss-free; R3/R4 status/FIFO behaviour is consistent with the Tube protocol.
- Reset and deselection reliably hang up the session, with clean re-selection/restart.
- FIQ `overflows` and `unexpected` remain zero during the agreed test workload.
- The serial recovery shell remains usable if the BBC terminal is unavailable.

Record the board revision, kernel SHA, Tube interface revision, measured FIQ maximum/frequency, workload and serial log alongside the test result. Any missed byte, unexplained FIQ, overflow or timing shortfall is a failure to investigate—not a result to waive.
