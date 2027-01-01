# Build and packaging scripts

The GitHub Actions workflow is the authoritative reproducible build. It uses the repository's Makefile entry points and produces a complete Raspberry Pi 4 SD-card image.

## Kernel and module

```sh
make kernel
make modules
```

The Raspberry Pi Linux source tree is fetched into `.sources/linux`. Build output and installed modules are written under `build/`.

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

The rootfs builder requires debootstrap, QEMU AArch64 user emulation and binfmt support. The image packager requires the Raspberry Pi 4 boot firmware files (`start4.elf`, `fixup4.dat` and the Broadcom firmware licence), device-tree compiler outputs and standard disk-image utilities.

The SD image layout is an MBR partition table with a FAT32 boot partition and an ext4 root partition. The package script emits a gzip-compressed image under `build/sdcard/`.

All generated files stay under `build/`; none of them are committed to the repository.
