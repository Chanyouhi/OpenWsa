#!/usr/bin/env bash
set -euo pipefail

OUT=/mnt/f/OpenWsaBuild/boot
WORK=/root/openwsa_m3_pack
mkdir -p "$OUT" "$WORK/mnt_s" "$WORK/mnt_v"

echo "[1/3] Preparing Dynamic system_m3.vhdx (openwsa_init + /misc fstab)..."
rm -f /tmp/sys_m3.raw
qemu-img convert -f vhdx -O raw /mnt/d/WSABuilds/WSA/system.vhdx "$WORK/system_m3.raw"
mountpoint -q "$WORK/mnt_s" && umount "$WORK/mnt_s"
mount -o rw,loop "$WORK/system_m3.raw" "$WORK/mnt_s"

install -m 0755 -o 0 -g 2000 "$OUT/openwsa_init" "$WORK/mnt_s/system/bin/wsa_init"
python3 - <<'PY'
import os
p = '/root/openwsa_m3_pack/mnt_s/system/bin/wsa_init'
os.setxattr(p, 'security.selinux', b'u:object_r:system_file:s0\x00')

for fn in ['fstab.1.windows', 'fstab.2.windows']:
    fp = f'/root/openwsa_m3_pack/mnt_s/system/etc/{fn}'
    txt = open(fp, 'r', encoding='utf-8').read()
    line = '/dev/block/sdh       /misc                   emmc      defaults                                   defaults'
    if '/misc' not in txt:
        if not txt.endswith('\n'):
            txt += '\n'
        txt += line + '\n'
        open(fp, 'w', encoding='utf-8', newline='\n').write(txt)
        os.setxattr(fp, 'security.selinux', b'u:object_r:system_file:s0\x00')
PY
sync
umount "$WORK/mnt_s"
e2fsck -p -f "$WORK/system_m3.raw" || true
qemu-img convert -f raw -O vhdx -o subformat=dynamic,block_size=1M "$WORK/system_m3.raw" "$OUT/system_m3.vhdx"
rm -f "$WORK/system_m3.raw"
qemu-img info "$OUT/system_m3.vhdx"

echo "[2/3] Preparing Dynamic vendor_m3.vhdx (by-name boot/misc symlinks + /misc fstab)..."
qemu-img convert -f vhdx -O raw /mnt/d/WSABuilds/WSA/vendor.vhdx "$WORK/vendor_m3.raw"
mountpoint -q "$WORK/mnt_v" && umount "$WORK/mnt_v"
mount -o rw,loop "$WORK/vendor_m3.raw" "$WORK/mnt_v"

python3 - <<'PY'
import os
rc_path = '/root/openwsa_m3_pack/mnt_v/etc/init/init.windows_x86_64.rc'
txt = open(rc_path, 'r', encoding='utf-8').read()
marker = '# OpenWSA M3 boot/misc block symlinks'
if marker not in txt:
    anchor = '    exec_start label_block_devices\n'
    inject = anchor + """
    # OpenWSA M3 boot/misc block symlinks
    mkdir /dev/block/by-name 0755 root root
    symlink /dev/block/${vendor.scsi_block_device.0:0:0:0} /dev/block/by-name/system
    symlink /dev/block/${vendor.scsi_block_device.0:0:0:1} /dev/block/by-name/vendor
    symlink /dev/block/${vendor.scsi_block_device.0:0:0:2} /dev/block/by-name/system_ext
    symlink /dev/block/${vendor.scsi_block_device.0:0:0:3} /dev/block/by-name/product
    symlink /dev/block/${vendor.scsi_block_device.0:0:0:4} /dev/block/by-name/userdata
    symlink /dev/block/${vendor.scsi_block_device.0:0:0:5} /dev/block/by-name/metadata
    symlink /dev/block/sdg /dev/block/by-name/boot
    symlink /dev/block/sdh /dev/block/by-name/misc
    restorecon /dev/block/sdg
    restorecon /dev/block/sdh
"""
    assert anchor in txt, 'anchor missing in init.windows_x86_64.rc'
    txt = txt.replace(anchor, inject, 1)
    open(rc_path, 'w', encoding='utf-8', newline='\n').write(txt)
    os.setxattr(rc_path, 'security.selinux', b'u:object_r:vendor_configs_file:s0\x00')

for fn in ['fstab.1.windows', 'fstab.2.windows']:
    fp = f'/root/openwsa_m3_pack/mnt_v/etc/{fn}'
    txt = open(fp, 'r', encoding='utf-8').read()
    line = 'SCSI=0:0:0:7      /misc                   emmc      defaults                                   defaults'
    if '/misc' not in txt:
        if not txt.endswith('\n'):
            txt += '\n'
        txt += line + '\n'
        open(fp, 'w', encoding='utf-8', newline='\n').write(txt)
        os.setxattr(fp, 'security.selinux', b'u:object_r:vendor_configs_file:s0\x00')
PY
sync
umount "$WORK/mnt_v"
e2fsck -p -f "$WORK/vendor_m3.raw" || true
qemu-img convert -f raw -O vhdx -o subformat=dynamic,block_size=1M "$WORK/vendor_m3.raw" "$OUT/vendor_m3.vhdx"
rm -f "$WORK/vendor_m3.raw"
qemu-img info "$OUT/vendor_m3.vhdx"

echo "[3/3] Creating clean empty Dynamic Factory Reset templates..."
truncate -s 16G "$WORK/userdata.empty.raw"
mkfs.ext4 -F -q -O ^metadata_csum -L userdata "$WORK/userdata.empty.raw"
qemu-img convert -f raw -O vhdx -o subformat=dynamic,block_size=1M "$WORK/userdata.empty.raw" "$OUT/userdata.empty.vhdx"
rm -f "$WORK/userdata.empty.raw"

truncate -s 16M "$WORK/metadata.empty.raw"
mkfs.ext4 -F -q -O ^metadata_csum -L metadata "$WORK/metadata.empty.raw"
qemu-img convert -f raw -O vhdx -o subformat=dynamic,block_size=1M "$WORK/metadata.empty.raw" "$OUT/metadata.empty.vhdx"
rm -f "$WORK/metadata.empty.raw"

ls -lh "$OUT/userdata.empty.vhdx" "$OUT/metadata.empty.vhdx"
echo "ALL M3 PARTITION IMAGES & TEMPLATES READY!"
