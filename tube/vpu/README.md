# PiTubeDirect VPU1 firmware

The firmware blob is derived from the Doorbell 1 implementation in
[hoglet67/PiTubeDirect](https://github.com/hoglet67/PiTubeDirect), specifically
`vidcore/tubevc.s` and its generated `tubevc_doorbell_asm` byte array in
`src/tubevc.c`.

Copyright (C) 2016 David Banks and Ed Spittles. It is distributed under the
GNU General Public License, version 3 only. The complete upstream licence is
preserved in `LICENSE.PiTubeDirect`.

`tubenux_vpu1_firmware.h` preserves the generated array with attribution.
`scripts/extract-vpu-firmware.py` extracts the exact 612-byte blob into the
Linux firmware-loader path:
`build/firmware/tubenux/tubenux-vpu1-doorbell.bin`.

The kernel module loads this as external firmware. It is intentionally not
linked into the GPL-2.0 Linux module.
