#!/bin/sh
# Fetch exfat-utils into out/tools for test image generation.
set -e
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
mkdir -p "$ROOT/out/tools"
cd "$ROOT/out/tools"
apt-get download exfat-utils
DEB=$(ls -1 exfat-utils_*.deb | head -1)
rm -rf root
dpkg-deb -x "$DEB" root || true
test -x root/sbin/mkexfatfs
echo "mkexfatfs ready: $ROOT/out/tools/root/sbin/mkexfatfs"
