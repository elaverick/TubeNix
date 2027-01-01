# TubeNix root filesystem

The target root filesystem is a minimal Debian arm64 userspace assembled with debootstrap. Linux and all userspace processes run on the Raspberry Pi; the BBC is only the physical terminal.

## Included userspace

- Debian arm64 base system.
- Bash as the interactive login shell.
- BusyBox static init and getty.
- kmod for loading the `tubenux` kernel module.
- Basic diagnostic tools: iproute2, ping, procps, less and CA certificates.
- Mounted devtmpfs, procfs, sysfs, tmpfs and devpts.
- A serial recovery getty on `ttyAMA0`.
- A Tube terminal getty on `ttyTUBE0`.

## Boot flow

1. The kernel mounts the ext4 root partition and starts `/init`.
2. `/init` mounts the standard virtual filesystems and starts BusyBox init.
3. `/etc/init.d/rcS` loads the TubeNix transport module.
4. The driver loads the PiTubeDirect VPU1 blob from `/lib/firmware/tubenux/`, launches the VPU bus sampler and registers `/dev/ttyTUBE0`.
5. BusyBox getty invokes `/sbin/tube-login` on the Tube TTY; that script configures a 40x25 dumb terminal and starts an interactive Bash login shell.

The firmware binary is generated from the attributed source array in `tube/vpu/tubenux_vpu1_firmware.h` by `scripts/extract-vpu-firmware.py`. The rootfs build script installs it separately from the GPL-2.0 kernel module.

## Build

`scripts/build-rootfs.sh` takes the kernel module installation tree produced by `make modules` and creates `build/rootfs`. It expects the VPU firmware blob under `build/firmware/tubenux/`. The CI workflow invokes the extraction step before building the root filesystem.
