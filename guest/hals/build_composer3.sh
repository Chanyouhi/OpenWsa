#!/usr/bin/env bash
set -euo pipefail
WORK="/mnt/f/OpenWsaBuild/tmp_c3_build"
rm -rf "$WORK"
mkdir -p "$WORK/vnd"
trap 'umount "$WORK/vnd" 2>/dev/null || true; rm -rf "$WORK"' EXIT

BIONIC=/mnt/f/OpenWsaBuild/toolchain/android-35-bionic/lib64

echo "=== [1/3] Compile android.hardware.graphics.composer3-service.openwsa ==="
clang -target x86_64-linux-android35 -ffreestanding -O2 -fPIE -fno-stack-protector -Wall -Wextra \
  -I/mnt/d/WSABuilds/OpenWsaSettings/guest/hals \
  -c /mnt/d/WSABuilds/OpenWsaSettings/guest/hals/openwsa_composer3_service.c \
  -o "$WORK/openwsa_composer3_service.o"
ld.lld -pie --dynamic-linker=/system/bin/linker64 --hash-style=gnu --eh-frame-hdr \
  -L"$BIONIC" -o "$WORK/android.hardware.graphics.composer3-service.openwsa" \
  "$WORK/openwsa_composer3_service.o" \
  -lbinder_ndk -llog -ldl -lc
llvm-strip --strip-unneeded "$WORK/android.hardware.graphics.composer3-service.openwsa"
ls -la "$WORK/android.hardware.graphics.composer3-service.openwsa"
readelf -d "$WORK/android.hardware.graphics.composer3-service.openwsa" | grep NEEDED

echo "=== [2/3] Mount vendor.vhdx & compile hwcomposer.openwsa.so ==="
qemu-img convert -f vhdx -O raw "/mnt/d/WSABuilds/WSA/vendor.vhdx" "$WORK/vendor.img"
truncate -s +16M "$WORK/vendor.img"
e2fsck -f -p "$WORK/vendor.img" || true
resize2fs "$WORK/vendor.img"
mount -o loop,rw "$WORK/vendor.img" "$WORK/vnd"
VND="$WORK/vnd"

clang -target x86_64-linux-android35 -ffreestanding -O2 -fPIC -fno-stack-protector -Wall -Wextra \
  -c /mnt/d/WSABuilds/OpenWsaSettings/guest/hals/openwsa_hwc2.c \
  -o "$WORK/openwsa_hwc2.o"
ld.lld -shared --hash-style=gnu --eh-frame-hdr --allow-shlib-undefined \
  -soname hwcomposer.openwsa.so \
  -L"$BIONIC" -L"$VND/lib64" \
  -o "$WORK/hwcomposer.openwsa.so" \
  "$WORK/openwsa_hwc2.o" \
  -lOpenglSystemCommon -lsync -llog -lc
llvm-strip --strip-unneeded "$WORK/hwcomposer.openwsa.so"
ls -la "$WORK/hwcomposer.openwsa.so"
readelf -d "$WORK/hwcomposer.openwsa.so" | grep NEEDED

echo "=== [3/3] Deploy hwcomposer.openwsa.so + Composer3 to vendor.vhdx ==="
HWC_SECTX=$(getfattr -n security.selinux --only-values "$VND/lib64/hw/hwcomposer.openwsa.so" 2>/dev/null | tr -d '\0' || echo "u:object_r:vendor_file:s0")
cp "$WORK/hwcomposer.openwsa.so" "$VND/lib64/hw/hwcomposer.openwsa.so"
chmod 0644 "$VND/lib64/hw/hwcomposer.openwsa.so"
chown 0:0 "$VND/lib64/hw/hwcomposer.openwsa.so"
setfattr -n security.selinux -v "$HWC_SECTX" "$VND/lib64/hw/hwcomposer.openwsa.so"

# Remove Microsoft proprietary hwcomposer-service.windows & its RC
rm -f "$VND/bin/hw/hwcomposer-service.windows" \
      "$VND/etc/init/hwcomposer-service.windows.rc"

# Install OpenWSA AIDL IComposer3 binary
cp "$WORK/android.hardware.graphics.composer3-service.openwsa" "$VND/bin/hw/android.hardware.graphics.composer3-service.openwsa"
chmod 0755 "$VND/bin/hw/android.hardware.graphics.composer3-service.openwsa"
chown 0:2000 "$VND/bin/hw/android.hardware.graphics.composer3-service.openwsa"
setfattr -n security.selinux -v "u:object_r:hal_graphics_composer_default_exec:s0" "$VND/bin/hw/android.hardware.graphics.composer3-service.openwsa"

cat > "$VND/etc/init/android.hardware.graphics.composer3-service.openwsa.rc" << 'EOF'
service vendor.hwcomposer-3 /vendor/bin/hw/android.hardware.graphics.composer3-service.openwsa
    class hal animation
    user system
    group graphics drmrpc
    capabilities SYS_NICE
    priority -10
    ioprio rt 0
    onrestart restart surfaceflinger
    task_profiles ServiceCapacityLow
EOF
chmod 0644 "$VND/etc/init/android.hardware.graphics.composer3-service.openwsa.rc"
chown 0:0 "$VND/etc/init/android.hardware.graphics.composer3-service.openwsa.rc"
setfattr -n security.selinux -v "u:object_r:vendor_configs_file:s0" "$VND/etc/init/android.hardware.graphics.composer3-service.openwsa.rc"

# Replace HIDL composer@2.4 entry in manifest.xml with AIDL composer3 manifest fragment
python3 - "$VND/etc/vintf/manifest.xml" << 'PY'
import sys, re, pathlib
p = pathlib.Path(sys.argv[1])
txt = p.read_text(encoding='utf-8')
new_txt = re.sub(r'\s*<hal format="hidl">\s*<name>android\.hardware\.graphics\.composer</name>.*?</hal>', '', txt, flags=re.S)
p.write_text(new_txt, encoding='utf-8')
print("Removed legacy HIDL composer@2.4 from vendor manifest.xml")
PY

cat > "$VND/etc/vintf/manifest/android.hardware.graphics.composer3-service.openwsa.xml" << 'EOF'
<manifest version="1.0" type="device">
    <hal format="aidl">
        <name>android.hardware.graphics.composer3</name>
        <version>1</version>
        <interface>
            <name>IComposer</name>
            <instance>default</instance>
        </interface>
    </hal>
</manifest>
EOF
chmod 0644 "$VND/etc/vintf/manifest/android.hardware.graphics.composer3-service.openwsa.xml"
chown 0:0 "$VND/etc/vintf/manifest/android.hardware.graphics.composer3-service.openwsa.xml"
setfattr -n security.selinux -v "u:object_r:vendor_configs_file:s0" "$VND/etc/vintf/manifest/android.hardware.graphics.composer3-service.openwsa.xml"

FC="$VND/etc/selinux/vendor_file_contexts"
if ! grep -q "android.hardware.graphics.composer3-service.openwsa" "$FC"; then
  echo "/vendor/bin/hw/android\.hardware\.graphics\.composer3-service\.openwsa   u:object_r:hal_graphics_composer_default_exec:s0" >> "$FC"
fi

CIL="$VND/etc/selinux/vendor_sepolicy.cil"
if ! grep -q "(allow hal_graphics_composer_default self (vsock_socket" "$CIL"; then
  cat >> "$CIL" << 'EOF'

; OpenWSA Native AIDL IComposer3 SELinux rules
(allow hal_graphics_composer_default self (vsock_socket (create connect bind listen accept getopt setopt getattr read write)))
(allow hal_graphics_composer_default gskserver_33_0 (vsock_socket (read write)))
(allow hal_graphics_composer_default hal_gskserver_service (service_manager (find)))
(allow hal_graphics_composer_default gskserver_33_0 (binder (call transfer)))
(allow hal_graphics_composer_default gpu_device_33_0 (chr_file (ioctl read write getattr lock append map open)))
(allow hal_graphics_composer_default hal_graphics_composer_service_33_0 (service_manager (add find)))
(allow hal_graphics_composer_default servicemanager_33_0 (binder (call transfer)))
(allow servicemanager_33_0 hal_graphics_composer_default (binder (call transfer)))
(allow servicemanager_33_0 hal_graphics_composer_default (dir (search)))
(allow servicemanager_33_0 hal_graphics_composer_default (file (read open)))
(allow servicemanager_33_0 hal_graphics_composer_default (process (getattr)))
(allow hal_graphics_composer_default surfaceflinger_33_0 (binder (call transfer)))
(allow surfaceflinger_33_0 hal_graphics_composer_default (binder (call transfer)))
(allow hal_graphics_composer_default windows-allocator-hal (fd (use)))
(allow hal_graphics_composer_default hal_graphics_allocator_default (fd (use)))
(allow hal_graphics_composer_default hal_graphics_allocator_default_tmpfs (file (read write map)))
(allow hal_graphics_composer_default windows-allocator-hal_tmpfs_33_0 (file (read write map)))
(allow hal_graphics_composer_default self (capability (sys_nice)))
EOF
fi

umount "$VND"
e2fsck -f -p "$WORK/vendor.img" || true
resize2fs -M "$WORK/vendor.img"
qemu-img convert -f raw -O vhdx -o subformat=dynamic "$WORK/vendor.img" "/mnt/d/WSABuilds/WSA/vendor.vhdx"
echo "COMPOSER3_PACKED_OK"
