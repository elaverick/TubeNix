#!/usr/bin/env bash
set -euo pipefail

ROOTFS="${1:-build/rootfs}"
MODULES="${2:-build/modules}"
KERNEL_RELEASE="$(cat build/kernel.release)"
SUITE="${DEBIAN_SUITE:-bookworm}"
MIRROR="${DEBIAN_MIRROR:-http://deb.debian.org/debian}"

ROOTFS="$(realpath -m "$ROOTFS")"
MODULES="$(realpath -m "$MODULES")"

if [[ ! -d "$MODULES/lib/modules/$KERNEL_RELEASE" ]]; then
  echo "Missing installed kernel modules for $KERNEL_RELEASE at $MODULES" >&2
  exit 1
fi

sudo rm -rf "$ROOTFS"
sudo mkdir -p "$ROOTFS"

sudo debootstrap --arch=arm64 --foreign --variant=minbase \
  "$SUITE" "$ROOTFS" "$MIRROR"

sudo cp /usr/bin/qemu-aarch64-static "$ROOTFS/usr/bin/qemu-aarch64-static"

# Use the real upstream resolver inside the chroot. On systemd-resolved
# hosts, /etc/resolv.conf may point only at the host loopback stub.
RESOLVER_FILE=/etc/resolv.conf
if grep -Eq '^nameserver[[:space:]]+(127\.|::1)' "$RESOLVER_FILE"; then
  for candidate in \
    /run/systemd/resolve/resolv.conf \
    /run/NetworkManager/no-stub-resolv.conf; do
    if [[ -s "$candidate" ]] && \
       grep -q '^nameserver' "$candidate" && \
       ! grep -Eq '^nameserver[[:space:]]+(127\.|::1)' "$candidate"; then
      RESOLVER_FILE="$candidate"
      break
    fi
  done
fi
sudo cp "$RESOLVER_FILE" "$ROOTFS/etc/resolv.conf"
if grep -Eq '^nameserver[[:space:]]+(127\.|::1)' "$ROOTFS/etc/resolv.conf"; then
  echo "No non-loopback DNS resolver is available for the ARM64 chroot" >&2
  exit 1
fi

sudo update-binfmts --enable qemu-aarch64 >/dev/null 2>&1 || true

sudo chroot "$ROOTFS" /debootstrap/debootstrap --second-stage

sudo tee "$ROOTFS/etc/apt/sources.list" >/dev/null <<EOF
deb $MIRROR $SUITE main
deb http://deb.debian.org/debian-security $SUITE-security main
EOF

# Do not attempt to start daemons during an offline image build.
sudo tee "$ROOTFS/usr/sbin/policy-rc.d" >/dev/null <<'EOF'
#!/bin/sh
exit 101
EOF
sudo chmod 755 "$ROOTFS/usr/sbin/policy-rc.d"

sudo chroot "$ROOTFS" env DEBIAN_FRONTEND=noninteractive apt-get update
sudo chroot "$ROOTFS" env DEBIAN_FRONTEND=noninteractive apt-get install --yes --no-install-recommends \
  bash busybox-static login passwd kmod iproute2 iputils-ping procps less ca-certificates

# The stock BusyBox init/getty applets are used; Bash is the interactive shell.
if ! sudo chroot "$ROOTFS" /bin/busybox --list | grep -qx init; then
  echo "busybox-static package does not contain init" >&2
  exit 1
fi
if ! sudo chroot "$ROOTFS" /bin/busybox --list | grep -qx getty; then
  echo "busybox-static package does not contain getty" >&2
  exit 1
fi
if [[ ! -x "$ROOTFS/bin/login" || ! -x "$ROOTFS/usr/bin/passwd" ]]; then
  echo "Debian login and passwd utilities were not installed" >&2
  exit 1
fi

sudo install -D -m 0755 rootfs/init "$ROOTFS/init"
sudo ln -sfn /init "$ROOTFS/sbin/init"
sudo install -D -m 0644 rootfs/inittab "$ROOTFS/etc/inittab"
sudo install -D -m 0755 rootfs/rcS "$ROOTFS/etc/init.d/rcS"
sudo install -D -m 0755 rootfs/serial-login "$ROOTFS/sbin/serial-login"
sudo install -D -m 0755 rootfs/tube-login "$ROOTFS/sbin/tube-login"
sudo install -D -m 0644 rootfs/securetty "$ROOTFS/etc/securetty"
sudo install -D -m 0755 rootfs/tubenux-fiq-status "$ROOTFS/usr/sbin/tubenux-fiq-status"
sudo install -D -m 0644 rootfs/profile "$ROOTFS/etc/profile"
sudo install -D -m 0644 rootfs/modules-load.conf \
  "$ROOTFS/etc/modules-load.d/tubenux.conf"

# VPU1 code is loaded as external firmware, not linked into the GPL-2.0
# kernel module. The extraction step writes this blob from PiTubeDirect's
# attributed GPL-3.0 source array.
VPU_FIRMWARE="${VPU_FIRMWARE:-build/firmware/tubenux/tubenux-vpu1-doorbell.bin}"
if [[ ! -s "$VPU_FIRMWARE" ]]; then
  echo "Missing PiTubeDirect VPU1 firmware blob: $VPU_FIRMWARE" >&2
  exit 1
fi
sudo install -D -m 0644 "$VPU_FIRMWARE" \
  "$ROOTFS/lib/firmware/tubenux/tubenux-vpu1-doorbell.bin"
sudo install -D -m 0644 tube/vpu/LICENSE.PiTubeDirect \
  "$ROOTFS/usr/share/doc/tubenux-vpu-firmware/copyright"
sudo install -D -m 0644 tube/vpu/README.md \
  "$ROOTFS/usr/share/doc/tubenux-vpu-firmware/README"

sudo mkdir -p "$ROOTFS/lib/modules"
sudo cp -a "$MODULES/lib/modules/$KERNEL_RELEASE" \
  "$ROOTFS/lib/modules/"
sudo depmod -b "$ROOTFS" "$KERNEL_RELEASE"

echo "tubenux" | sudo tee "$ROOTFS/etc/modules" >/dev/null
echo "tubenux" | sudo tee "$ROOTFS/etc/hostname" >/dev/null
sudo tee "$ROOTFS/etc/issue" >/dev/null <<'EOF'
TubeNix - Raspberry Pi Linux text terminal
EOF

sudo mkdir -p "$ROOTFS/root"
sudo tee "$ROOTFS/root/.bashrc" >/dev/null <<'EOF'
export TERM=dumb
export PS1='tubenux:\w# '
EOF

sudo install -D -m 0644 rootfs/bash_profile "$ROOTFS/root/.bash_profile"

# Remove build-only QEMU and apt caches from the target filesystem.
sudo rm -f "$ROOTFS/usr/bin/qemu-aarch64-static"
sudo rm -f "$ROOTFS/usr/sbin/policy-rc.d"
sudo rm -rf "$ROOTFS/var/lib/apt/lists/"* "$ROOTFS/var/cache/apt/archives/"*
sudo chown -R root:root "$ROOTFS"

echo "Root filesystem ready: $ROOTFS"
