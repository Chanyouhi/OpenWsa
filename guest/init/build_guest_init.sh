#!/usr/bin/env bash
set -euo pipefail

SRC_DIR=/mnt/d/WSABuilds/OpenWsaSettings/guest/init
OUT_DIR=/mnt/f/OpenWsaBuild/boot
KERNEL=/mnt/f/OpenWsaBuild/kernel/bzImage-6.6.162-openwsa

mkdir -p "$OUT_DIR"
WORK=/tmp/openwsa_guest_init
rm -rf "$WORK"
mkdir -p "$WORK/ramdisk"

echo "[1/4] Compiling static x86_64 guest binaries..."
gcc -O2 -static -Wall -Wextra -Werror "$SRC_DIR/openwsa_ramdisk_init.c" -o "$WORK/openwsa_ramdisk_init"
strip --strip-unneeded "$WORK/openwsa_ramdisk_init"

gcc -O2 -static -Wall -Wextra -Werror "$SRC_DIR/openwsa_init.c" -lz -o "$WORK/openwsa_init"
strip --strip-unneeded "$WORK/openwsa_init"

gcc -O2 -static -Wall -Wextra -Werror "$SRC_DIR/openwsa_block_symlinks.c" -o "$WORK/openwsa_block_symlinks"
strip --strip-unneeded "$WORK/openwsa_block_symlinks"

cp -f "$WORK/openwsa_ramdisk_init" "$OUT_DIR/openwsa_ramdisk_init"
cp -f "$WORK/openwsa_init" "$OUT_DIR/openwsa_init"
cp -f "$WORK/openwsa_block_symlinks" "$OUT_DIR/openwsa_block_symlinks"
ls -lh "$OUT_DIR/openwsa_ramdisk_init" "$OUT_DIR/openwsa_init" "$OUT_DIR/openwsa_block_symlinks"

echo "[2/4] Building standard gzip newc stock_ramdisk.cpio.gz..."
RD="$WORK/ramdisk"
mkdir -p "$RD/first_stage_ramdisk" "$RD/system" "$RD/dev" "$RD/proc" "$RD/sys" \
         "$RD/mnt" "$RD/vendor" "$RD/system_ext" "$RD/product" "$RD/metadata" "$RD/data"
install -m 0755 "$WORK/openwsa_ramdisk_init" "$RD/init"

(cd "$RD" && find . -mindepth 1 | LC_ALL=C sort | cpio -o -H newc --owner=0:0 --quiet | gzip -9 > "$OUT_DIR/stock_ramdisk.cpio.gz")
ls -lh "$OUT_DIR/stock_ramdisk.cpio.gz"

echo "[3/4] Packing ANDROID! v3 stock_boot.img (64 MiB) + Dynamic boot.vhdx..."
python3 /mnt/d/WSABuilds/OpenWsaSettings/tools/ota/openwsa_ota.py make-boot-img \
    --kernel "$KERNEL" \
    --ramdisk "$OUT_DIR/stock_ramdisk.cpio.gz" \
    --cmdline "androidboot.hardware=windows_x86_64" \
    --os-major 14 --os-minor 0 --os-patch 0 \
    --pad-mb 64 \
    --output "$OUT_DIR/stock_boot.img"

python3 /mnt/d/WSABuilds/OpenWsaSettings/tools/ota/openwsa_ota.py inspect-boot-img \
    --input "$OUT_DIR/stock_boot.img"

qemu-img convert -f raw -O vhdx -o subformat=dynamic,block_size=1M \
    "$OUT_DIR/stock_boot.img" "$OUT_DIR/boot.vhdx"
qemu-img info "$OUT_DIR/boot.vhdx"

echo "[4/4] Building Dynamic misc.vhdx (4 MiB clean AOSP BCB)..."
dd if=/dev/zero of="$WORK/misc.raw" bs=1M count=4 status=none
qemu-img convert -f raw -O vhdx -o subformat=dynamic,block_size=1M \
    "$WORK/misc.raw" "$OUT_DIR/misc.vhdx"
qemu-img info "$OUT_DIR/misc.vhdx"

echo "ALL M3-1 GUEST INIT & BOOT/MISC IMAGES BUILT SUCCESSFULLY!"
