#!/bin/bash
set -e
VHDX=/mnt/d/WSABuilds/WSA/system.vhdx
MNT=/mnt/wsa_sys_rw
SRC=/root/wsa_work/services.jar

echo '=== connect vhdx ==='
modprobe nbd max_part=8 || true
qemu-nbd --disconnect /dev/nbd0 2>/dev/null || true
sleep 1
qemu-nbd --connect=/dev/nbd0 "$VHDX"
sleep 1

echo '=== mount ==='
mkdir -p "$MNT"
mount /dev/nbd0 "$MNT"
ls -la "$MNT/system/framework/services.jar"

echo '=== backup image jar ==='
if [ ! -f /root/wsa_work/services.jar.image_before_bridge ]; then
  cp -a "$MNT/system/framework/services.jar" /root/wsa_work/services.jar.image_before_bridge
fi
ls -la /root/wsa_work/services.jar.image_before_bridge

echo '=== replace services.jar ==='
cp "$SRC" "$MNT/system/framework/services.jar"
chown 0:0 "$MNT/system/framework/services.jar"
chmod 644 "$MNT/system/framework/services.jar"
sync
ls -la "$MNT/system/framework/services.jar"
unzip -l "$MNT/system/framework/services.jar" | head -8
unzip -p "$MNT/system/framework/services.jar" classes.dex | strings | grep -m3 'WsaBridge' || true

echo '=== unmount + fsck ==='
umount "$MNT"
qemu-nbd --disconnect /dev/nbd0
sleep 1
qemu-nbd --connect=/dev/nbd0 "$VHDX"
sleep 1
e2fsck -fy /dev/nbd0 || true
qemu-nbd --disconnect /dev/nbd0
echo '=== deployed ==='
