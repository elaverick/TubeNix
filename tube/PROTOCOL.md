# Tube console transport

## Contract

The Tube-facing terminal endpoint must provide a byte stream in each direction:

- **BBC to Pi:** keyboard and terminal input bytes.
- **Pi to BBC:** terminal output bytes.

Linux should expose the connection as a TTY so Bash and terminal applications use ordinary reads, writes, termios settings and job control.

## Protocol facts to establish

Before implementing a driver, record the exact versions and evidence for:

1. PiTubeDirect hardware revision and physical connection.
2. PiTubeDirect firmware/software revision running on the Pi.
3. Tube host protocol and channel allocation used by the BBC-side terminal client.
4. Packet framing, maximum transfer size, status/handshake semantics and flow control.
5. Reset, disconnect and error behaviour.
6. How the BBC client enters/exits terminal mode and handles cursor control, character sets and control keys.

Do not infer Tube channel semantics from generic second-processor Tube documentation alone. The BBC-to-Pi Tube host role and the PiTubeDirect implementation must be treated as the source of truth.

## Implementation boundary

The Pi is the Tube host and owns Linux execution. The BBC-side code is only the terminal endpoint. It must not be responsible for scheduling Linux processes, hosting a filesystem, or interpreting shell commands.

A first prototype may use a userspace transport process while the protocol is validated. The target integration is a Linux TTY driver which:
- registers a dedicated TTY device;
- queues received bytes into the TTY flip buffer;
- transmits writes with correct framing and flow control;
- supports useful termios settings where applicable;
- prevents unbounded buffering and handles back-pressure;
- reports transport failure without hanging the kernel.

A separate serial console should remain available for kernel diagnostics during early hardware development.
