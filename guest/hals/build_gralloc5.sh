#!/usr/bin/env bash
set -euo pipefail
WORK="/mnt/f/OpenWsaBuild/tmp_g5_build"
rm -rf "$WORK"
mkdir -p "$WORK/vnd"
trap 'umount "$WORK/vnd" 2>/dev/null || true; rm -rf "$WORK"' EXIT

BIONIC64=/mnt/f/OpenWsaBuild/toolchain/android-35-bionic/lib64
BIONIC32=/mnt/f/OpenWsaBuild/toolchain/android-35-bionic/lib32
SRC=/mnt/d/WSABuilds/OpenWsaSettings/guest/hals

echo "=== [1/4] Compile android.hardware.graphics.allocator-V2-service.openwsa (x86_64) ==="
clang -target x86_64-linux-android35 -ffreestanding -O2 -fPIE -fno-stack-protector -Wall -Wextra \
  -I"$SRC" -c "$SRC/openwsa_allocator_service.c" -o "$WORK/alloc.o"
ld.lld -pie --dynamic-linker=/system/bin/linker64 --hash-style=gnu --eh-frame-hdr \
  -L"$BIONIC64" -o "$WORK/android.hardware.graphics.allocator-V2-service.openwsa" \
  "$WORK/alloc.o" -lbinder_ndk -llog -lc
llvm-strip --strip-unneeded "$WORK/android.hardware.graphics.allocator-V2-service.openwsa"
ls -la "$WORK/android.hardware.graphics.allocator-V2-service.openwsa"
readelf -d "$WORK/android.hardware.graphics.allocator-V2-service.openwsa" | grep NEEDED

echo "=== [2/4] Compile mapper.openwsa.so (x86_64) ==="
clang -target x86_64-linux-android35 -ffreestanding -O2 -fPIC -fno-stack-protector -Wall -Wextra \
  -I"$SRC" -c "$SRC/openwsa_mapper5.c" -o "$WORK/mapper64.o"
ld.lld -shared --hash-style=gnu --eh-frame-hdr -soname mapper.openwsa.so \
  -L"$BIONIC64" -o "$WORK/mapper64.openwsa.so" \
  "$WORK/mapper64.o" -llog -lc
llvm-strip --strip-unneeded "$WORK/mapper64.openwsa.so"
ls -la "$WORK/mapper64.openwsa.so"
readelf -d "$WORK/mapper64.openwsa.so" | grep NEEDED
nm -D "$WORK/mapper64.openwsa.so" | grep AIMapper_loadIMapper

echo "=== [3/4] Compile mapper.openwsa.so (i686 32-bit) ==="
clang -target i686-linux-android35 -ffreestanding -O2 -fPIC -fno-stack-protector -Wall -Wextra \
  -I"$SRC" -c "$SRC/openwsa_mapper5.c" -o "$WORK/mapper32.o"
ld.lld -shared --hash-style=gnu --eh-frame-hdr -soname mapper.openwsa.so \
  -L"$BIONIC32" -o "$WORK/mapper32.openwsa.so" \
  "$WORK/mapper32.o" -llog -lc
llvm-strip --strip-unneeded "$WORK/mapper32.openwsa.so"
ls -la "$WORK/mapper32.openwsa.so"
readelf -d "$WORK/mapper32.openwsa.so" | grep NEEDED
nm -D "$WORK/mapper32.openwsa.so" | grep AIMapper_loadIMapper

echo "=== [4/4] Deploy Gralloc5 to vendor.vhdx (removing LAST 2 MS graphics binaries!) ==="
qemu-img convert -f vhdx -O raw "/mnt/d/WSABuilds/WSA/vendor.vhdx" "$WORK/vendor.img"
truncate -s +16M "$WORK/vendor.img"
e2fsck -f -p "$WORK/vendor.img" || true
resize2fs "$WORK/vendor.img"
mount -o loop,rw "$WORK/vendor.img" "$WORK/vnd"
VND="$WORK/vnd"

# Remove Microsoft proprietary allocator@4.0 & mapper@4.0 binaries, RC, and VINTF XMLs (and any temp diag rc)
rm -f "$VND/bin/hw/android.hardware.graphics.allocator@4.0-service.windows" \
      "$VND/etc/init/android.hardware.graphics.allocator@4.0-service.windows.rc" \
      "$VND/etc/init/zz_openwsa_diag.rc" \
      "$VND/etc/vintf/manifest/android.hardware.graphics.allocator@4.0.windows.xml" \
      "$VND/etc/vintf/manifest/android.hardware.graphics.mapper@4.0-windows.xml" \
      "$VND/lib64/hw/android.hardware.graphics.mapper@4.0-impl.windows.so" \
      "$VND/lib/hw/android.hardware.graphics.mapper@4.0-impl.windows.so"

# Install OpenWSA AIDL IAllocator V2 service binary
cp "$WORK/android.hardware.graphics.allocator-V2-service.openwsa" \
   "$VND/bin/hw/android.hardware.graphics.allocator-V2-service.openwsa"
chmod 0755 "$VND/bin/hw/android.hardware.graphics.allocator-V2-service.openwsa"
chown 0:2000 "$VND/bin/hw/android.hardware.graphics.allocator-V2-service.openwsa"
setfattr -n security.selinux -v "u:object_r:hal_graphics_allocator_default_exec:s0" \
         "$VND/bin/hw/android.hardware.graphics.allocator-V2-service.openwsa"

# Install OpenWSA AIMapper V5 shared libraries (64-bit & 32-bit SP-HAL)
# Install in hw/ AND symlink in lib{,64}/ so android_load_sphal_library("mapper.openwsa.so") works regardless of sphal search.paths
cp "$WORK/mapper64.openwsa.so" "$VND/lib64/hw/mapper.openwsa.so"
chmod 0644 "$VND/lib64/hw/mapper.openwsa.so"
chown 0:0 "$VND/lib64/hw/mapper.openwsa.so"
setfattr -n security.selinux -v "u:object_r:same_process_hal_file:s0" "$VND/lib64/hw/mapper.openwsa.so"
ln -sf "hw/mapper.openwsa.so" "$VND/lib64/mapper.openwsa.so"
setfattr -h -n security.selinux -v "u:object_r:same_process_hal_file:s0" "$VND/lib64/mapper.openwsa.so"

cp "$WORK/mapper32.openwsa.so" "$VND/lib/hw/mapper.openwsa.so"
chmod 0644 "$VND/lib/hw/mapper.openwsa.so"
chown 0:0 "$VND/lib/hw/mapper.openwsa.so"
setfattr -n security.selinux -v "u:object_r:same_process_hal_file:s0" "$VND/lib/hw/mapper.openwsa.so"
ln -sf "hw/mapper.openwsa.so" "$VND/lib/mapper.openwsa.so"
setfattr -h -n security.selinux -v "u:object_r:same_process_hal_file:s0" "$VND/lib/mapper.openwsa.so"

# Init RC for IAllocator V2
cat > "$VND/etc/init/android.hardware.graphics.allocator-V2-service.openwsa.rc" << 'EOF'
service vendor.graphics.allocator-v2 /vendor/bin/hw/android.hardware.graphics.allocator-V2-service.openwsa
    class hal animation
    user system
    group graphics drmrpc
    capabilities SYS_NICE
    onrestart restart surfaceflinger
    task_profiles ServiceCapacityLow
EOF
chmod 0644 "$VND/etc/init/android.hardware.graphics.allocator-V2-service.openwsa.rc"
chown 0:0 "$VND/etc/init/android.hardware.graphics.allocator-V2-service.openwsa.rc"
setfattr -n security.selinux -v "u:object_r:vendor_configs_file:s0" \
         "$VND/etc/init/android.hardware.graphics.allocator-V2-service.openwsa.rc"

# VINTF manifest for AIDL IAllocator V2
cat > "$VND/etc/vintf/manifest/android.hardware.graphics.allocator-V2-service.openwsa.xml" << 'EOF'
<manifest version="1.0" type="device">
    <hal format="aidl">
        <name>android.hardware.graphics.allocator</name>
        <version>2</version>
        <interface>
            <name>IAllocator</name>
            <instance>default</instance>
        </interface>
    </hal>
</manifest>
EOF
chmod 0644 "$VND/etc/vintf/manifest/android.hardware.graphics.allocator-V2-service.openwsa.xml"
chown 0:0 "$VND/etc/vintf/manifest/android.hardware.graphics.allocator-V2-service.openwsa.xml"
setfattr -n security.selinux -v "u:object_r:vendor_configs_file:s0" \
         "$VND/etc/vintf/manifest/android.hardware.graphics.allocator-V2-service.openwsa.xml"

# VINTF manifest for Stable-C AIMapper V5 native passthrough HAL
# NOTE: format="native" MUST NOT have <name> inside <interface> (libvintf requires empty interface name)!
cat > "$VND/etc/vintf/manifest/android.hardware.graphics.mapper-V5-openwsa.xml" << 'EOF'
<manifest version="1.0" type="device">
    <hal format="native">
        <name>mapper</name>
        <version>5.0</version>
        <interface>
            <instance>openwsa</instance>
        </interface>
    </hal>
</manifest>
EOF
chmod 0644 "$VND/etc/vintf/manifest/android.hardware.graphics.mapper-V5-openwsa.xml"
chown 0:0 "$VND/etc/vintf/manifest/android.hardware.graphics.mapper-V5-openwsa.xml"
setfattr -n security.selinux -v "u:object_r:vendor_configs_file:s0" \
         "$VND/etc/vintf/manifest/android.hardware.graphics.mapper-V5-openwsa.xml"

# Restore clean init.windows_x86_64.rc if backup exists (removes any temporary diag start adbd)
if [ -f "/mnt/f/OpenWsaBuild/init.windows_x86_64.rc.orig" ]; then
  cp "/mnt/f/OpenWsaBuild/init.windows_x86_64.rc.orig" "$VND/etc/init/init.windows_x86_64.rc"
  chmod 0644 "$VND/etc/init/init.windows_x86_64.rc"
  chown 0:0 "$VND/etc/init/init.windows_x86_64.rc"
  setfattr -n security.selinux -v "u:object_r:vendor_configs_file:s0" "$VND/etc/init/init.windows_x86_64.rc"
fi

# SELinux service_contexts for AIMapper V5 passthrough HAL (mapper/openwsa)
SC="$VND/etc/selinux/vendor_service_contexts"
if ! grep -q "^mapper/openwsa " "$SC"; then
  sed -i '1a mapper/openwsa u:object_r:hal_graphics_mapper_service:s0' "$SC"
fi
chmod 0644 "$SC"
chown 0:0 "$SC"
setfattr -n security.selinux -v "u:object_r:vendor_service_contexts_file:s0" "$SC"

# SELinux file_contexts
FC="$VND/etc/selinux/vendor_file_contexts"
FC_CTX=$(getfattr --only-values -n security.selinux "$FC" 2>/dev/null || echo "u:object_r:vendor_configs_file:s0")
if ! grep -q "android.hardware.graphics.allocator-V2-service.openwsa" "$FC"; then
  echo "/vendor/bin/hw/android\.hardware\.graphics\.allocator-V2-service\.openwsa   u:object_r:hal_graphics_allocator_default_exec:s0" >> "$FC"
fi
if ! grep -q "mapper\.openwsa\.so" "$FC"; then
  echo "/vendor/lib(64)?/(hw/)?mapper\.openwsa\.so   u:object_r:same_process_hal_file:s0" >> "$FC"
fi
setfattr -n security.selinux -v "$FC_CTX" "$FC"

# SELinux CIL policy for hal_graphics_allocator_default & mapper/openwsa
CIL="$VND/etc/selinux/vendor_sepolicy.cil"
CIL_CTX=$(getfattr --only-values -n security.selinux "$CIL" 2>/dev/null || echo "u:object_r:vendor_configs_file:s0")
if ! grep -q "; OpenWSA Native AIDL IAllocator V2 SELinux rules" "$CIL"; then
  cat >> "$CIL" << 'EOF'

; OpenWSA Native AIDL IAllocator V2 SELinux rules
(allow hal_graphics_allocator_default gpu_device_33_0 (chr_file (ioctl read write getattr lock append map open)))
(allow hal_graphics_allocator_default self (capability (sys_nice)))
(allow hal_graphics_allocator_default servicemanager_33_0 (binder (call transfer)))
(allow servicemanager_33_0 hal_graphics_allocator_default (binder (call transfer)))
(allow servicemanager_33_0 hal_graphics_allocator_default (dir (search)))
(allow servicemanager_33_0 hal_graphics_allocator_default (file (read open)))
(allow servicemanager_33_0 hal_graphics_allocator_default (process (getattr)))
(allow hal_graphics_allocator_default hal_graphics_allocator_service_33_0 (service_manager (add find)))
(allow surfaceflinger_33_0 hal_graphics_allocator_default (fd (use)))
(allow surfaceflinger_33_0 hal_graphics_allocator_default (binder (call transfer)))
(allow hal_graphics_allocator_default surfaceflinger_33_0 (binder (call transfer)))
(allow hal_graphics_composer_default hal_graphics_allocator_default (fd (use)))
EOF
fi
# Ensure all legacy windows-allocator-hal & tmpfs rules + OpenWSA composer/camera/mapper client rules exist
python3 - "$CIL" << 'PY'
import sys, pathlib
p = pathlib.Path(sys.argv[1])
txt = p.read_text(encoding='utf-8')
extra = []
for line in txt.splitlines():
    s = line.strip()
    if not s.startswith('(allow '):
        continue
    if 'windows-allocator-hal_tmpfs_33_0' in s:
        m = s.replace('windows-allocator-hal_tmpfs_33_0', 'hal_graphics_allocator_default_tmpfs')
        if 'windows-allocator-hal' in m:
            m = m.replace('windows-allocator-hal', 'hal_graphics_allocator_default')
        if m not in txt and m not in extra:
            extra.append(m)
    elif 'windows-allocator-hal' in s and 'windows-allocator-hal_exec' not in s and 'windows-allocator-hal_tmpfs' not in s:
        m = s.replace('windows-allocator-hal', 'hal_graphics_allocator_default')
        if m not in txt and m not in extra:
            extra.append(m)

# Ensure OpenWSA Composer3 & Camera HAL are recognized as hal_graphics_allocator_client
# and all legacy mapper_hwservice clients can find AIMapper V5 (hal_graphics_mapper_service)
must_have = [
    "(typeattributeset hal_graphics_allocator_client (hal_graphics_composer_default hal_camera_default))",
    "(allow hal_graphics_composer_default hal_graphics_allocator_default (binder (call transfer)))",
    "(allow hal_graphics_allocator_default hal_graphics_composer_default (binder (call transfer)))",
    "(allow hal_camera_default hal_graphics_allocator_default (binder (call transfer)))",
    "(allow hal_graphics_allocator_default hal_camera_default (binder (call transfer)))",
]
for m in must_have:
    if m not in txt and m not in extra:
        extra.append(m)

if extra:
    p.write_text(txt + "\n; OpenWSA Gralloc5 mirrored & client SELinux rules\n" + "\n".join(extra) + "\n", encoding='utf-8')
    print(f"Added {len(extra)} Gralloc5 SELinux rules")
else:
    print("All Gralloc5 SELinux rules already present")
PY
setfattr -n security.selinux -v "$CIL_CTX" "$CIL"
getfattr -d -m security.selinux "$SC" "$FC" "$CIL"

# Verify no undefined CIL symbols against system/etc/selinux/mapping/33.0.cil if SYS_MNT is passed
if [ -n "${SYS_MNT:-}" ] && [ -f "$SYS_MNT/system/etc/selinux/mapping/33.0.cil" ]; then
  echo "=== Verifying hal_graphics_allocator CIL symbols ==="
  grep -h "hal_graphics_allocator_service_33_0" "$SYS_MNT/system/etc/selinux/mapping/33.0.cil" "$CIL" | head -n 5 || true
  if ! grep -q "hal_graphics_allocator_service_33_0" "$SYS_MNT/system/etc/selinux/mapping/33.0.cil" "$CIL"; then
    echo "WARNING: hal_graphics_allocator_service_33_0 not in 33.0.cil — checking exact service type name:"
    SVC_TYPE=$(grep -oE "hal_graphics_allocator[a-z0-9_]*service[a-z0-9_]*" "$SYS_MNT/system/etc/selinux/mapping/33.0.cil" "$SYS_MNT/system/etc/selinux/plat_sepolicy.cil" | sort -u | head -n 1 || true)
    echo "Found SVC_TYPE=$SVC_TYPE"
    if [ -n "$SVC_TYPE" ]; then
      sed -i "s/hal_graphics_allocator_service_33_0/$SVC_TYPE/g" "$CIL"
    else
      sed -i "/hal_graphics_allocator_service_33_0/d" "$CIL"
    fi
  fi
fi

umount "$VND"
e2fsck -f -p "$WORK/vendor.img" || true
resize2fs -M "$WORK/vendor.img"
qemu-img convert -f raw -O vhdx -o subformat=dynamic "$WORK/vendor.img" "/mnt/d/WSABuilds/WSA/vendor.vhdx"
echo "GRALLOC5_PACKED_OK"
