#!/bin/bash
set -e
cd /root/wsa_work

echo '=== copy bridge smali ==='
cp bridge_smali/com/android/server/adb/WsaBridge*.smali classes.dex_smali/com/android/server/adb/
ls -la classes.dex_smali/com/android/server/adb/WsaBridge*.smali

echo '=== patch AdbService ==='
python3 - <<'PY'
from pathlib import Path
p = Path('classes.dex_smali/com/android/server/adb/AdbService.smali')
s = p.read_text(encoding='utf-8')
needle = '''    invoke-virtual {v0, v1, v3, p0}, Landroid/content/ContentResolver;->registerContentObserver(Landroid/net/Uri;ZLandroid/database/ContentObserver;)V
    :try_end_22
'''
repl = '''    invoke-virtual {v0, v1, v3, p0}, Landroid/content/ContentResolver;->registerContentObserver(Landroid/net/Uri;ZLandroid/database/ContentObserver;)V

    iget-object v0, p0, Lcom/android/server/adb/AdbService;->mContentResolver:Landroid/content/ContentResolver;

    invoke-static {v0}, Lcom/android/server/adb/WsaBridge;->start(Landroid/content/ContentResolver;)V
    :try_end_22
'''
if 'Lcom/android/server/adb/WsaBridge;->start' in s:
    print('already patched')
else:
    assert needle in s, 'registerContentObservers needle not found'
    s = s.replace(needle, repl, 1)
    p.write_text(s, encoding='utf-8')
    print('patched AdbService.smali')
PY
grep -n -C 3 'WsaBridge' classes.dex_smali/com/android/server/adb/AdbService.smali

echo '=== backup services.jar ==='
cp -n services.jar services.jar.bak_before_bridge || true
ls -la services.jar*
