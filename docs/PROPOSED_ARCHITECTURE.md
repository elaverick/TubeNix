# TubeNix proposed architecture

**Status:** Proposed direction; feasibility work required before implementation  
**Repository baseline:** `main` at `26b4beed0dd129cb17b637e536d503091b6e12b6` (1 January 2027)  
**Target hardware:** Raspberry Pi 4 (BCM2711) connected to a BBC Micro through a PiTubeDirect-compatible Tube interface  
**Operating system:** Native AArch64 Linux on the Pi, initially based on Raspberry Pi's `rpi-6.12.y` kernel

## 1. Purpose and intended result

TubeNix is a small Linux system in which the Raspberry Pi is the computer and the BBC Micro is its keyboard and text terminal. Linux owns the filesystem, processes, memory, networking and command shell. The BBC provides keyboard input and displays text through its existing MOS and Tube facilities.

The desired user experience is:

1. The Pi boots Linux independently and brings up the Tube interface.
2. The BBC selects the TubeNix co-processor using the established PiTubeDirect-style selection mechanism (initially targeting Native ARM processor ID 15, subject to confirming the pinned processor table).
3. The BBC performs Ctrl-Break.
4. The Pi presents the expected parasite startup behaviour and establishes the MOS input/output service.
5. The BBC displays a Linux login prompt. The user can log in and use a normal Linux shell.

The BBC should not need a newly installed or programmed sideways ROM, nor should it need to load and run a BBC BASIC terminal program. The BBC's existing MOS remains responsible for its keyboard, display and host-side Tube interface.

This is a text-terminal system. It does not require a graphical desktop, X11, Wayland or a framebuffer user interface.

## 2. Architectural decision

**Keep Linux running natively on the Pi and reuse the PiTubeDirect Tube implementation as the hardware/protocol reference. Do not try to run Linux as an ordinary program inside PiTubeDirect's Native ARM environment.**

PiTubeDirect's Native ARM mode executes native code directly on the Pi's ARM CPU in a bare-metal environment. It is not a virtual machine or a general-purpose application host for a Linux kernel. Handing the processor from PiTubeDirect to Linux would make Linux take control of the CPU and would not leave PiTubeDirect's Native ARM runtime available alongside it.

Instead, TubeNix should retain the useful split already demonstrated by PiTubeDirect:

- VideoCore VPU1 performs the time-critical Tube GPIO/bus sampling.
- An ARM-side fast interrupt path handles each event and maintains the Tube ULA state.
- Normal Linux execution handles higher-level services and passes terminal data to and from Linux userspace.

The current proposal is to integrate that fast path into the AArch64 Linux kernel. This is **Option B**, and it is a feasibility target rather than a proven design. The initial target is the BCM2711 legacy interrupt controller's direct FIQ path, requested with the Raspberry Pi 4 boot setting `enable_gic=0`, because PiTubeDirect's RPi4 implementation uses the legacy Doorbell 1 FIQ enable register. The design must not be considered settled until firmware routing, the active interrupt controller and timing have been demonstrated on a Pi 4.

## 3. Tube hardware and real-time handling

### VPU1

Retain the PiTubeDirect VPU1 bus-sampling firmware initially. It already contains the time-critical GPIO sampling logic and Doorbell 1 notification mechanism used by PiTubeDirect.

The existing 612-byte firmware blob, its extraction script and the Raspberry Pi firmware launch mechanism are useful starting points. Pin the exact upstream PiTubeDirect source revision and record the binary's provenance and hash before making further changes.

The VPU firmware is not, by itself, a complete Tube implementation. In PiTubeDirect, it works with the ARM-side fast interrupt handler and Tube ULA code. TubeNix must preserve that division unless testing shows it is unsuitable.

### AArch64 fast interrupt path

The Linux implementation must service Tube events in a dedicated fast path, not through an ordinary Linux IRQ handler that runs per bus access.

The fast path is responsible for the Tube-facing behaviour that must be correct at bus-cycle time:

- acknowledge and consume VPU Doorbell 1 events;
- maintain the Tube ULA register and status semantics;
- maintain the four Tube register channels and their correct FIFO/buffering behaviour;
- implement reset and processor-selection state;
- keep the Tube read-ahead/status state ready for the BBC's next access;
- place higher-level input/output data into bounded hand-off queues for normal Linux processing.

It must not perform normal TTY operations, memory allocation, filesystem access, logging or work that can sleep. Those belong in normal Linux context.

The ARM64 kernel has an FIQ exception path, but the current Raspberry Pi 6.12 implementation installs its root FIQ handler during kernel initialisation. It is not equivalent to registering a normal interrupt handler from a loadable module. The FIQ integration is therefore implemented as a small built-in irqchip component, with an explicit ring-buffer interface to the rest of TubeNix.

The device-tree overlay configures Tube GPIOs but does not request Doorbell 1 as a GIC SPI. The kernel FIQ probe maps the legacy ARM interrupt controller's core-0 FIQ pending and enable registers and installs an ARM64 root FIQ handler. The boot image requests `enable_gic=0`, which Raspberry Pi documents as selecting the legacy interrupt controller rather than the GIC-400. Confirm the effective controller selection from the live device tree and runtime diagnostics on the target board; the firmware setting alone is not proof.

### Mandatory feasibility gates

Before extending the terminal implementation, prove the following on the target Pi 4:

1. Doorbell 1 can be routed to the intended ARM64 FIQ path while Linux is running, without breaking other firmware or Linux interrupt users.
2. The FIQ handler can consume events and update the Tube-facing state within the timing requirements of the BBC Tube interface.
3. Events are not lost or overwritten under sustained Tube traffic and heavy Linux CPU, memory and I/O load.
4. The VPU firmware, memory ordering and MMIO access behave as expected with the Linux cache and interrupt configuration.
5. The live firmware-provided device tree and kernel logs confirm that the legacy interrupt controller is selected and Doorbell 1 is routed to the core-0 FIQ vector.

Instrument and measure the path. A successful kernel build or an interrupt counter increment is not evidence that the Tube timing is correct.

If this route cannot meet the timing or interrupt-routing requirements, stop and reassess the hardware boundary. A VPU-local Tube ULA or another dedicated real-time implementation is a fallback to investigate; a normal Linux per-cycle IRQ is not an acceptable substitute.

## 4. Tube protocol and co-processor personality

TubeNix must present a recognisable Tube co-processor to the BBC MOS. It must not treat the Tube as a generic pair of byte-stream registers.

The implementation needs the documented semantics for R1 through R4, including their status bits, directionality, FIFO depths, read-ahead behaviour, reset and selection. In particular, R1 is asymmetric; it is not simply a conventional full-duplex FIFO.

The target host-visible startup sequence is the established parasite protocol:

- The parasite sends its startup message through R1.
- It terminates that message with a zero byte.
- It waits for the host response on R2.
- Any subsequent host/parasite transfer must use the appropriate Tube register protocol rather than assuming all communication is R1 text.

Processor selection must be handled using the same host-side convention as PiTubeDirect. The initial target is its Native ARM processor ID, 15, so that the BBC can use the familiar `*FX 151,230,15` selection followed by Ctrl-Break. Confirm this against the pinned upstream processor table before treating the ID as final. Do not allocate a new ID without checking compatibility.

The co-processor personality should only become active when selected and reset by the BBC. Linux itself should boot independently; starting Linux must not unconditionally present a login session to the Tube before the BBC has selected TubeNix.

## 5. Parasite ROMs and MOS services

It is important to distinguish a **BBC-side sideways ROM** from a **parasite-side ROM or service implementation**.

### No new BBC-side ROM

The BBC does not need a new TubeNix ROM installed, burned or loaded into its sideways ROM sockets. Its existing MOS already knows how to communicate with a Tube co-processor. TubeNix lives on the Pi side of that interface.

### Where parasite ROMs live

PiTubeDirect keeps parasite-side ROM images and service code on the Pi:

- Its emulated 6502 Tube cores use ROM images held by the Pi and map/copy those images into the emulated parasite memory.
- Its emulated ARM2 core similarly uses a Pi-resident ARM parasite ROM image.
- These are not BBC sideways ROMs. They belong to the parasite implementation on the Pi.

TubeNix is not proposing to emulate a 6502 or ARM2 parasite processor. Linux runs on the Pi's real ARM CPU. Those emulator ROM images are therefore not required for the Linux terminal.

### Native ARM is different

PiTubeDirect's Native ARM co-processor is not just an emulated CPU with a conventional ROM image. Its Pi-resident implementation establishes a native ARM co-processor environment, installs SWI/service handlers, performs the Tube reset/startup exchange, and provides operations such as `OS_Write0`, `OS_WriteC`, `OS_ReadLine`, `OS_Byte` and `OS_CLI`. Its ARM BASIC image is copied into Pi memory when needed; that is not a BBC-side ROM.

TubeNix should follow this Native ARM model at the protocol boundary, but it does not need to reproduce the whole Native ARM operating environment or provide ARM BASIC. It needs a **minimal Pi-resident TubeNix parasite personality/service layer** that makes the BBC MOS keyboard and display available to the Linux terminal.

The minimum service surface should cover the startup exchange and the MOS input/output operations needed for a text console. The implementation should be based on the relevant PiTubeDirect Native ARM code and the documented Tube/MOS protocol, not on an assumption that a complete RISC OS or ARM BASIC environment is required.

If investigation shows that a particular MOS startup path requires a parasite ROM payload or a language-transfer image, that image must be stored and versioned on the Pi and delivered using the proper Tube transfer protocol. It must never be installed on the BBC as a new sideways ROM. Do not invent or include an unnecessary ROM binary merely because other PiTubeDirect emulators use one.

The implementation should record the provenance, version and licence of every ROM or service image it distributes.

## 6. Linux terminal integration

Linux should expose the BBC console to userspace through a normal Linux TTY or equivalent terminal interface.

A Linux-side bridge will connect the Tube/MOS service layer to that interface:

- BBC keyboard input is delivered to the Linux terminal input path.
- Linux terminal output is converted into the appropriate MOS/Tube output operations for the BBC display.
- Normal Linux TTY line discipline, login handling and shell behaviour remain in use.
- The login session is activated only when TubeNix has been selected and reset.
- Escape, Ctrl-C, reset and disconnect/reselection behaviour must be defined and handled cleanly.

The intended first experience is a conventional login prompt followed by Bash, not a BBC BASIC program pretending to be a terminal. The initial terminal scope is text output and keyboard input; full ANSI terminal emulation and advanced full-screen applications are not prerequisites.

The existing `/dev/ttyTUBE0` implementation is useful as a starting point for the Linux TTY-facing portion, but its current R1-only, ordinary-IRQ transport must not be treated as the final Tube backend. The existing unconditional getty configuration must also change so that a login prompt is not started before TubeNix has been selected.

## 7. Existing repository work

The repository at the baseline commit already contains useful assets:

| Existing path | Intended treatment |
|---|---|
| `tube/vpu/tubenux_vpu1_firmware.h` | Retain initially as the PiTubeDirect-derived VPU firmware source blob; pin provenance. |
| `tube/vpu/LICENSE.PiTubeDirect` | Retain and review alongside the firmware's actual source and distribution obligations. |
| `scripts/extract-vpu-firmware.py` | Retain; it extracts the 612-byte firmware blob for packaging. |
| `tube/tubenux-overlay.dts` | Retain the GPIO/pin configuration as a starting point; revisit interrupt routing and ownership. |
| `kernel/drivers/tubenux/tubenux.c` | Reuse the Linux TTY scaffolding, firmware loading and hardware setup where appropriate; replace its per-event ordinary IRQ/R1-only state machine. |
| `rootfs/` | Retain the minimal Debian arm64 userspace and recovery serial-console arrangements; change Tube login activation. |
| `Makefile` and `.github/workflows/build.yml` | Retain the Raspberry Pi 6.12 kernel build and image packaging pipeline; extend it for built-in FIQ integration and testing. |
| `tube/terminal.bas` | Retain only as a low-level diagnostic. It is not part of the target user experience. |
| `README.md` and `tube/PROTOCOL.md` | Update after the architecture is validated. They currently describe the earlier custom R1 terminal prototype. |

The current `tube/PROTOCOL.md` also has an address error: it labels `&FEF8/&FEF9` as BBC host registers. The BBC host register window is `&FEE0-&FEE7`; the parasite register window is `&FEF8-&FEFF`. The existing BASIC diagnostic was corrected to use `&FEE0/&FEE1`, but the protocol document still needs correcting.

## 8. Licensing and source provenance

PiTubeDirect is GPL-3.0. The Linux kernel is generally GPL-2.0-only, and the current TubeNix module declares GPL-2.0. Do not copy PiTubeDirect GPL-3.0 implementation code into a GPL-2.0-only kernel component on the assumption that the licences are compatible.

Before implementation:

- pin the upstream PiTubeDirect revision being used as a reference;
- identify the exact licence and provenance of the VPU firmware and any ROM/service images;
- keep notices and corresponding source with distributed firmware;
- obtain compatible permission where needed, or implement the kernel-side Tube logic independently from the published protocol and hardware documentation;
- review the distribution arrangement rather than assuming that placing components in separate files resolves all licence questions.

This is a design constraint to resolve early, not a reason to discard PiTubeDirect's technical work.

## 9. Development sequence and success criteria

The work should proceed in stages, with each stage proving an important assumption before the next one depends on it.

1. **Establish the reference baseline.** Pin PiTubeDirect source and firmware provenance. Record the Tube ULA, interrupt and startup behaviour that TubeNix needs.
2. **Prove ARM64 FIQ feasibility.** Establish the Doorbell 1 route, install a built-in FIQ path and measure event handling under stress. Do not add more terminal functionality until this is proven.
3. **Restore complete Tube semantics.** Implement and test R1–R4, FIFO/status behaviour, reset and co-processor selection against the published protocol and reference behaviour.
4. **Implement the Native ARM-style TubeNix personality.** Handle the startup exchange and the minimal MOS services needed for keyboard and screen I/O. No BBC-side ROM or BASIC terminal should be required.
5. **Bridge to Linux.** Connect the MOS service layer to a normal Linux TTY and start getty only when the TubeNix personality is active.
6. **Validate on real hardware.** Test selection, Ctrl-Break, startup, login, interactive shell use, reset, Escape, sustained traffic and recovery on the actual Pi 4, Tube interface and BBC Micro.

A CI build is necessary but not sufficient. The finished result requires physical hardware testing, particularly for the FIQ timing and the MOS startup/service exchange.

## 10. Explicit non-goals

- Running the Linux kernel as a Native ARM application inside PiTubeDirect.
- Requiring a new BBC sideways ROM.
- Requiring the user to load a BBC BASIC terminal client.
- Emulating a 6502 or ARM2 parasite processor to run Linux.
- Reimplementing PiTubeDirect's VPU bus sampler without a demonstrated need.
- Requiring a GUI, X11, Wayland or a framebuffer desktop.
- Implementing the complete RISC OS or ARM BASIC operating environment when only a text console is needed.

## 11. Primary technical references

Use these as the starting points in a new context. Re-check the pinned revisions before making implementation decisions.

### PiTubeDirect

- Repository: https://github.com/hoglet67/PiTubeDirect
- Current reference revision checked for this proposal: `a524731f877ad2a6572df248191994abad2f8f2b`
- Tube bus FIQ handler: https://github.com/hoglet67/PiTubeDirect/blob/a524731f877ad2a6572df248191994abad2f8f2b/src/tube.S
- Tube ULA and register/FIFO behaviour: https://github.com/hoglet67/PiTubeDirect/blob/a524731f877ad2a6572df248191994abad2f8f2b/src/tube-ula.c
- Co-processor selection and dispatch: https://github.com/hoglet67/PiTubeDirect/blob/a524731f877ad2a6572df248191994abad2f8f2b/src/tube-client.c
- Native ARM startup and command environment: https://github.com/hoglet67/PiTubeDirect/blob/a524731f877ad2a6572df248191994abad2f8f2b/src/copro-armnative.c
- Native ARM SWI implementation: https://github.com/hoglet67/PiTubeDirect/blob/a524731f877ad2a6572df248191994abad2f8f2b/src/tube-swi.c
- Licence: https://github.com/hoglet67/PiTubeDirect/blob/a524731f877ad2a6572df248191994abad2f8f2b/LICENSE

### Raspberry Pi Linux

- Raspberry Pi Linux `rpi-6.12.y` branch: https://github.com/raspberrypi/linux/tree/rpi-6.12.y
- ARM64 interrupt/FIQ initialisation: https://github.com/raspberrypi/linux/blob/rpi-6.12.y/arch/arm64/kernel/irq.c
- ARM64 exception entry and FIQ dispatch: https://github.com/raspberrypi/linux/blob/rpi-6.12.y/arch/arm64/kernel/entry-common.c

### Tube protocol

- BBC Master Advanced Reference Manual: use the parasite startup and Tube register descriptions as the protocol authority. In particular, keep the host and parasite register address windows distinct and preserve the documented R1–R4 semantics.
