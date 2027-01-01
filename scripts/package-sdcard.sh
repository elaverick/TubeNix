#!/usr/bin/env bash
set -euo pipefail

ROOTFS="${1:-build/rootfs}"
BOOT_SRC="${2:-build/boot-src}"
ARTIFACTS="${3:-build/artifacts}"
OUTPUT="${4:-build/sdcard}"

ROOTFS="$(realpath "$ROOTFS")"
BOOT_SRC="$(realpath "$BOOT_SRC")"
ARTIFACTS="$(realpath "$ARTIFACTS")"
OUTPUT="$(realpath -m "$OUTPUT")"

IMAGE="$OUTPUT/tubenux-rpi4.img"
BOOT_MOUNT="$OUTPUT/mnt-boot"
ROOT_MOUNT="$OUTPUT/mnt-root"
LOOPDEV=""

for required in Image bcm2711-rpi-4-b.dtb tubenux.dtbo tubenux.ko; do
  test -s "$ARTIFACTS/$required" || {
    echo "Missing build artefact: $ARTIFACTS/$required" >&2
    exit 1
  }
done

test -x "$ROOTFS/init" || {
  echo "Root filesystem has no executable /init" >&2
  exit 1
}
# Both terminals are part of the runtime image: serial recovery and the
# selection-gated BBC Tube login.
test -x "$ROOTFS/sbin/tube-login" || {
  echo "Root filesystem has no BBC Tube login program" >&2
  exit 1
}
test -x "$ROOTFS/sbin/serial-login" || {
  echo "Root filesystem has no serial recovery login program" >&2
  exit 1
}
test -x "$ROOTFS/bin/login" || {
  echo "Root filesystem has no Linux login program" >&2
  exit 1
}
test -x "$ROOTFS/usr/bin/passwd" || {
  echo "Root filesystem has no passwd utility" >&2
  exit 1
}
grep -qx 'ttyTUBE0' "$ROOTFS/etc/securetty" || {
  echo "Root login is not permitted on ttyTUBE0" >&2
  exit 1
}
test -x "$ROOTFS/usr/sbin/tubenux-fiq-status" || {
  echo "Root filesystem has no TubeNix FIQ status utility" >&2
  exit 1
}
test -s "$ROOTFS/lib/firmware/tubenux/tubenux-vpu1-doorbell.bin" || {
  echo "Root filesystem is missing the PiTubeDirect VPU1 firmware" >&2
  exit 1
}

test -s "$BOOT_SRC/start4.elf" || {
  echo "Missing Raspberry Pi 4 boot firmware start4.elf" >&2
  exit 1
}
test -s "$BOOT_SRC/fixup4.dat" || {
  echo "Missing Raspberry Pi 4 boot firmware fixup4.dat" >&2
  exit 1
}
test -s "$BOOT_SRC/overlays/disable-bt.dtbo" || {
  echo "Missing Raspberry Pi disable-bt overlay" >&2
  exit 1
}

mkdir -p "$OUTPUT/boot/overlays" "$BOOT_MOUNT" "$ROOT_MOUNT"
cp "$BOOT_SRC/start4.elf" "$OUTPUT/boot/start4.elf"
cp "$BOOT_SRC/fixup4.dat" "$OUTPUT/boot/fixup4.dat"
mkdir -p "$OUTPUT/boot/overlays"
cp "$BOOT_SRC/overlays/disable-bt.dtbo" "$OUTPUT/boot/overlays/disable-bt.dtbo"
if [[ -f "$BOOT_SRC/LICENCE.broadcom" ]]; then
  cp "$BOOT_SRC/LICENCE.broadcom" "$OUTPUT/boot/LICENCE.broadcom"
fi
cp "$ARTIFACTS/Image" "$OUTPUT/boot/Image"
cp "$ARTIFACTS/bcm2711-rpi-4-b.dtb" "$OUTPUT/boot/bcm2711-rpi-4-b.dtb"
cp "$ARTIFACTS/tubenux.dtbo" "$OUTPUT/boot/overlays/tubenux.dtbo"

cat > "$OUTPUT/boot/config.txt" <<'EOF'
arm_64bit=1
# PiTubeDirect uses the BCM2711 legacy interrupt controller FIQ path.
enable_gic=0
enable_uart=1
kernel=Image
device_tree=bcm2711-rpi-4-b.dtb
dtoverlay=disable-bt
dtoverlay=tubenux
disable_overscan=1
EOF

cat > "$OUTPUT/boot/cmdline.txt" <<'EOF'
console=ttyAMA0,115200 root=/dev/mmcblk0p2 rootfstype=ext4 rootwait rw fsck.repair=yes init=/init loglevel=7
EOF

# Create an MBR SD-card image with 1 MiB of alignment/tail slack:
# 512 MiB FAT boot + ext4 root ending at 2048 MiB.
# Use MiB (binary) consistently; 2048M would be decimal MB and too small.
sudo rm -f "$IMAGE"
truncate -s 2049MiB "$IMAGE"
test "$(stat -c '%s' "$IMAGE")" -ge "$((2048 * 1024 * 1024))"
parted -s "$IMAGE" mklabel msdos
parted -s "$IMAGE" mkpart primary fat32 1MiB 513MiB
parted -s "$IMAGE" set 1 boot on
parted -s "$IMAGE" mkpart primary ext4 513MiB 2048MiB

cleanup() {
  set +e
  sudo umount "$BOOT_MOUNT" 2>/dev/null
  sudo umount "$ROOT_MOUNT" 2>/dev/null
  if [[ -n "$LOOPDEV" ]]; then
    sudo losetup -d "$LOOPDEV" 2>/dev/null
  fi
}
trap cleanup EXIT

LOOPDEV="$(sudo losetup --find --show --partscan "$IMAGE")"
sudo partprobe "$LOOPDEV"
sudo udevadm settle
test -b "${LOOPDEV}p1" && test -b "${LOOPDEV}p2" || {
  echo "Loop partition devices were not created for $LOOPDEV" >&2
  exit 1
}

sudo mkfs.vfat -F 32 "${LOOPDEV}p1"
sudo mkfs.ext4 -F -L TUBENIX_ROOT "${LOOPDEV}p2"

sudo mount "${LOOPDEV}p1" "$BOOT_MOUNT"
sudo mount "${LOOPDEV}p2" "$ROOT_MOUNT"
# FAT does not support Unix ownership; copy boot files without preserving owner/group.
sudo cp -r "$OUTPUT/boot/." "$BOOT_MOUNT/"
sudo cp -a "$ROOTFS/." "$ROOT_MOUNT/"
sync

sudo umount "$BOOT_MOUNT"
sudo umount "$ROOT_MOUNT"
sudo losetup -d "$LOOPDEV"
LOOPDEV=""
trap - EXIT

gzip -1 -f "$IMAGE"
echo "Flashable Raspberry Pi 4 image: $IMAGE.gz"
