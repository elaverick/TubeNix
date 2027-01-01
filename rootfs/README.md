# Root filesystem

The initial root filesystem should be deliberately small and conventional. It runs on the Pi, not on the BBC.

Required first-stage components:

- `/sbin/init` with a deterministic boot sequence.
- `/bin/sh` for recovery and init scripts.
- Bash as the interactive login shell.
- BusyBox applets for basic administration and diagnostics.
- `/dev`, `/proc`, `/sys`, and `/run` mounted during startup.
- A getty or equivalent login process attached to the Tube-backed TTY when that driver exists.

The first CI milestone builds the kernel only. Root filesystem packaging will be added once a bootable kernel and a concrete Tube TTY device interface have been established. This avoids shipping an apparently complete image with a fabricated or unimplemented console device.
