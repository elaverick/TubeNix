# TubeNix root filesystem

The target root filesystem is a minimal Debian arm64 userspace. Linux and all userspace processes run on the Raspberry Pi. The BBC terminal is exposed as a Linux TTY and is activated only after the Native ARM co-processor is selected and the Tube reset/startup handshake completes.

## Included userspace

- Debian arm64 base system.
- Bash, Debian's normal login/passwd utilities, and BusyBox static init/getty.
- kmod for loading the `tubenux` VPU1 launcher and Native ARM MOS-to-TTY bridge.
- Basic diagnostic tools: iproute2, ping, procps, less and CA certificates.
- Mounted devtmpfs, procfs, sysfs, tmpfs and devpts.
- A serial recovery getty on `ttyAMA0`.
- A selection-gated getty on `ttyTUBE0`, presenting a normal Linux username/password prompt before Bash.
- `/usr/sbin/tubenux-fiq-status` to inspect FIQ counters and interrupt-controller messages.

`ttyTUBE0` is registered at boot, but its TTY port activation blocks until the BBC selects co-processor 15 and the Native ARM startup handshake completes. Deselect or reset hangs up the session. Root authentication is permitted on `ttyTUBE0`; set the root password from the serial recovery shell before the first BBC login.

## Boot flow

1. The kernel mounts the ext4 root partition and starts `/init`.
2. `/init` mounts the standard virtual filesystems and starts BusyBox init.
3. `/etc/init.d/rcS` loads the `tubenux` module.
4. The module enables the built-in ARM64 Doorbell 1 FIQ path, loads the VPU1 blob from `/lib/firmware/tubenux/`, launches the sampler and services Tube register cycles in FIQ context.
5. The session worker waits for Native ARM selection (ID 15) and a released Tube reset, sends the parasite startup banner, and waits for the MOS R2 acknowledgement.
6. BusyBox starts serial recovery and a getty waiting on `ttyTUBE0`. The Tube getty receives input through Native ARM OS_ReadC requests and sends output through R1.

The firmware binary is generated from the attributed source array in `tube/vpu/tubenux_vpu1_firmware.h` by `scripts/extract-vpu-firmware.py`. The rootfs build script installs it separately from the GPL-2.0 kernel module.

## Build

`scripts/build-rootfs.sh` takes the kernel module installation tree produced by `make modules` and creates `build/rootfs`. It expects the VPU firmware blob under `build/firmware/tubenux/`. The CI workflow invokes the extraction step before building the root filesystem.
## First login

The serial recovery getty intentionally opens a root Bash shell without authentication so the image remains recoverable during bring-up. On first boot, connect to the PL011 serial console and run:

```sh
passwd
```

Choose a root password. The BBC Tube terminal then presents the standard Debian login prompt; log in as `root` using that password. The serial recovery console remains available if Tube bring-up fails.
