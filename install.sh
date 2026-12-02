#!/usr/bin/env bash
# Install fanctl: build the kernel module and install the helper script.
set -euo pipefail

SRC=$(cd "$(dirname "$0")" && pwd)
KDIR=/usr/lib/modules/$(uname -r)/build

echo "==> Building fanctl kernel module"
make -C "$KDIR" M="$SRC" modules

echo "==> Installing kernel module"
sudo install -Dm644 "$SRC/fanctl.ko" "/lib/modules/$(uname -r)/extra/fanctl.ko"
sudo depmod -a

echo "==> Installing CLI"
sudo install -Dm755 "$SRC/fanctl" /usr/local/bin/fanctl

echo "==> Loading module"
sudo modprobe fanctl

echo "==> Done. Try: fanctl set 60 ; fanctl status ; fanctl auto"
echo "NOTE: To load automatically at boot, add 'fanctl' to /etc/modules-load.d/fanctl.conf"
