#!/bin/bash
set -e
cd /root/wsa_work
python3 - <<'PY'
import zipfile, os
src = 'services.jar'
tmp = 'services.jar.new'
with zipfile.ZipFile(src, 'r') as zin:
    with zipfile.ZipFile(tmp, 'w') as zout:
        for item in zin.infolist():
            data = zin.read(item.filename)
            if item.filename == 'classes.dex':
                data = open('classes_new_bridge.dex', 'rb').read()
                print('replacing classes.dex, bytes=', len(data), 'compress=', item.compress_type)
            zout.writestr(item, data, compress_type=item.compress_type)
os.replace(tmp, src)
print('jar size', os.path.getsize(src))
PY
unzip -l services.jar | head -8
rm -rf /tmp/jarcheck
mkdir -p /tmp/jarcheck
unzip -o services.jar classes.dex -d /tmp/jarcheck >/dev/null
ls -la /tmp/jarcheck/classes.dex
rm -rf /tmp/jarcheck_smali
baksmali d /tmp/jarcheck/classes.dex -o /tmp/jarcheck_smali --api 34
grep -n 'WsaBridge;->start' /tmp/jarcheck_smali/com/android/server/adb/AdbService.smali
ls -la /tmp/jarcheck_smali/com/android/server/adb/WsaBridge.smali
