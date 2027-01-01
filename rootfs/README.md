# TubeNix root filesystem

The target root filesystem is a minimal Debian arm64 userspace. Linux and all userspace processes run on the Raspberry Pi. The BBC terminal is not yet implemented.

## Included userspace

- Debian arm64 base system.
- Bash and BusyBox static init/getty.
- kmod for loading the `tubenux` VPU1/FIQ capture module.
- Basic diagnostic tools: iproute2, ping, procps, less and CA certificates.
- Mounted devtmpfs, procfs, sysfs, tmpfs and devpts.
- A serial recovery getty on `ttyAMA0`.
- `/usr/sbin/tubenux-fiq-status` to inspect FIQ counters and interrupt-controller messages.

There is deliberately no getty on `ttyTUBE0`. The current module does not register a Tube TTY, and the BBC login is gated until complete Tube ULA semantics and the MOS service bridge exist.

## Boot flow

1. The kernel mounts the ext4 root partition and starts `/init`.
2. `/init` mounts the standard virtual filesystems and starts BusyBox init.
3. `/etc/init.d/rcS` loads the `tubenux` module.
4. The module enables the built-in ARM64 Doorbell 1 FIQ capture path, loads the PiTubeDirect VPU1 blob from `/lib/firmware/tubenux/`, launches the VPU bus sampler and drains captured events in normal Linux context.
5. BusyBox starts the serial recovery login. No BBC-side login is started yet.

The firmware binary is generated from the attributed source array in `tube/vpu/tubenux_vpu1_firmware.h` by `scripts/extract-vpu-firmware.py`. The rootfs build script installs it separately from the GPL-2.0 kernel module.

## Build

`scripts/build-rootfs.sh` takes the kernel module installation tree produced by `make modules` and creates `build/rootfs`. It expects the VPU firmware blob under `build/firmware/tubenux/`. The CI workflow invokes the extraction step before building the root filesystem.