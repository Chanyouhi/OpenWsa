#!/bin/bash
set -e
cd /root/wsa_work
rm -rf bridge_classes bridge_dex bridge_smali
mkdir -p bridge_classes bridge_dex bridge_smali

echo '=== javac ==='
AJAR=/usr/lib/android-sdk/platforms/android-23/android.jar
javac -source 8 -target 8 -cp "$AJAR" -d bridge_classes /mnt/d/WSABuilds/OpenWsaSettings/android/WsaBridge.java 2>&1
find bridge_classes -type f | head

echo '=== d8 ==='
java -cp r8.jar com.android.tools.r8.D8 --release --min-api 34 --lib "$AJAR" --output bridge_dex $(find bridge_classes -name '*.class') 2>&1
ls -la bridge_dex

echo '=== baksmali ==='
baksmali d bridge_dex/classes.dex -o bridge_smali --api 34 2>&1
find bridge_smali -type f | head -20
