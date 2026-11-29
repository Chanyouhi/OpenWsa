#!/bin/bash
set -e
cd /root/wsa_work
rm -f classes_new_bridge.dex
echo '=== assemble ==='
time smali a --api 34 classes.dex_smali -o classes_new_bridge.dex
ls -la classes_new_bridge.dex
echo '=== verify ==='
rm -rf /tmp/verify_bridge_smali
baksmali d classes_new_bridge.dex -o /tmp/verify_bridge_smali --api 34
ls -la /tmp/verify_bridge_smali/com/android/server/adb/WsaBridge.smali
grep -n 'WsaBridge;->start' /tmp/verify_bridge_smali/com/android/server/adb/AdbService.smali
