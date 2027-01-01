# Build and packaging scripts

The GitHub Actions workflow is the authoritative reproducible build. It compiles the Raspberry Pi kernel image and device tree, prepares the module build tree, builds the TubeNix external MOS-to-TTY bridge module, creates the minimal Debian arm64 root filesystem, and packages a Raspberry Pi 4 SD-card image.

## Kernel and Tube module

```sh
make kernel
make modules
```

The build starts from the Raspberry Pi `bcm2711_defconfig`, then applies the TubeNix text-terminal configuration fragment. The fragment removes the local display/input, USB, sound, media, Bluetooth, KVM and optional filesystems while retaining SD/MMC, ext4, Ethernet, PL011, firmware and Tube support. Optional in-tree modules are not built: essential root storage/filesystem and firmware support are built into the kernel, and TubeNix is the only module installed in the initial image. Symbol version CRCs are disabled so the external module can be built against `modules_prepare` without compiling every optional in-tree module. Because `modules_prepare` does not produce `Module.symvers`, modpost runs in warning mode; CI then verifies every module import against the actual `__ksymtab` entries in `vmlinux`.

The Raspberry Pi Linux source tree is fetched into `.sources/linux`. Build output and installed TubeNix module files are written under `build/`.

## VPU firmware

```sh
python3 scripts/extract-vpu-firmware.py
```

The script extracts the 612-byte PiTubeDirect VPU1 Doorbell 1 image into `build/firmware/tubenux/tubenux-vpu1-doorbell.bin`. This is kept separate from the Linux module and packaged under `/lib/firmware`.

## Root filesystem and SD image

```sh
bash scripts/build-rootfs.sh
bash scripts/package-sdcard.sh
```

The rootfs builder requires debootstrap, QEMU user emulation and binfmt support. The image packager requires the Raspberry Pi 4 boot firmware files (`start4.elf`, `fixup4.dat`, the Broadcom firmware licence and the standard `disable-bt` overlay), plus device-tree compiler and standard disk-image utilities.

The SD image layout is an MBR partition table with a FAT32 boot partition and an ext4 root partition. The package script emits a gzip-compressed image under `build/sdcard/`.

All generated files stay under `build/`; none of them are committed to the repository.

## External-module symbol validation

The kernel is built with `modules_prepare` rather than building every optional in-tree module. With symbol versioning disabled this does not produce a normal `Module.symvers`, so modpost is run in warning mode. CI does not trust that warning-only result: `scripts/check-module-exports.sh` compares every undefined symbol in `tubenux.ko` with the actual `__ksymtab` and `__ksymtab_gpl` entries in the linked `vmlinux`. Any import without a real kernel export fails the build. The full import/export match report is included with the CI artifact as `tubenux-symbol-check.txt`.
