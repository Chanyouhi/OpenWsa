#!/usr/bin/env bash
# 构建 OpenWsa 语音桥 Android TTS 引擎 APK（纯 Java，无原生库）。
#
#   ./build_tts_engine.sh                 # 输出到 ./apks/openwsa-tts-engine.apk
#   ./build_tts_engine.sh -o /tmp/x.apk   # 指定输出
#
# 需要：Android SDK（aapt2 / d8 / apksigner / android.jar）、JDK 17+、keytool。
# SDK 路径按环境变量 ANDROID_SDK_ROOT / ANDROID_HOME，或 /root/Android/Sdk 自动探测。
#
# 签名与仓库其它组件同一套：openwsa_platform.jks / 别名 openwsa_platform / 口令 openwsa，
# 默认密钥目录 /mnt/f/OpenWsaBuild/a15/keys（与 guest/overlays、tools/a15 一致），可用环境变量覆盖：
#   OPENWSA_PLATFORM_KEY_DIR / OPENWSA_PLATFORM_KEYSTORE / OPENWSA_PLATFORM_KEY_ALIAS / OPENWSA_PLATFORM_KEY_PASS
# 密钥不存在时按 tools/a15/remap_wsa_apks_a15.py 的同一参数现场生成。
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
proj="$here/OpenWsaTtsEngine"
out="$here/apks/openwsa-tts-engine.apk"

while [ $# -gt 0 ]; do
    case "$1" in
        -o) out="${2:-}"; shift 2 ;;
        -h|--help) sed -n '2,12p' "$0"; exit 0 ;;
        *) echo "未知参数：$1" >&2; exit 1 ;;
    esac
done
mkdir -p "$(dirname "$out")" "$here/apks"

# --- 工具链定位 -------------------------------------------------------------
sdk="${ANDROID_SDK_ROOT:-${ANDROID_HOME:-}}"
if [ -z "$sdk" ]; then
    for c in /root/Android/Sdk "$HOME/Android/Sdk" /opt/android-sdk; do
        [ -d "$c" ] && sdk="$c" && break
    done
fi
[ -n "$sdk" ] && [ -d "$sdk" ] || { echo "找不到 Android SDK，设置 ANDROID_SDK_ROOT" >&2; exit 1; }

bt=$(ls -d "$sdk"/build-tools/*/ 2>/dev/null | sort -V | tail -1)
[ -n "$bt" ] || { echo "找不到 build-tools" >&2; exit 1; }
for tool in aapt2 d8 apksigner zipalign; do
    [ -x "$bt$tool" ] || { echo "缺少 build-tools/$tool" >&2; exit 1; }
done
android_jar=$(ls "$sdk"/platforms/android-*/android.jar 2>/dev/null | sort -V | tail -1)
[ -n "$android_jar" ] || { echo "找不到 platforms/*/android.jar" >&2; exit 1; }
command -v javac >/dev/null || { echo "缺少 javac（JDK 17+）" >&2; exit 1; }
command -v keytool >/dev/null || { echo "缺少 keytool" >&2; exit 1; }

echo "SDK        : $sdk"
echo "build-tools: $bt"
echo "android.jar: $android_jar"

work=$(mktemp -d "${TMPDIR:-/tmp}/openwsa-tts.XXXXXX")
trap 'rm -rf "$work"' EXIT

# --- 1. 清单 + 资源（无资源）------------------------------------------------
echo "==> [1/5] aapt2 link"
"$bt"aapt2 link \
    --manifest "$proj/AndroidManifest.xml" \
    -I "$android_jar" \
    --min-sdk-version 29 --target-sdk-version 35 \
    -o "$work/base.apk"

# --- 2. Java -> class -------------------------------------------------------
echo "==> [2/5] javac"
mkdir -p "$work/classes"
javac -source 11 -target 11 -encoding UTF-8 -Xlint:-options \
    -cp "$android_jar" -d "$work/classes" \
    $(find "$proj/src" -name '*.java')

# --- 3. class -> classes.dex ------------------------------------------------
echo "==> [3/5] d8"
mkdir -p "$work/dex"
"$bt"d8 --release --min-api 29 --lib "$android_jar" \
    --output "$work/dex" \
    $(find "$work/classes" -name '*.class')

# --- 4. 组装 APK -----------------------------------------------------------
echo "==> [4/5] 组装 APK"
python3 - "$work/base.apk" "$work/unaligned.apk" "$work/dex/classes.dex" <<'PY'
import shutil, sys, zipfile
base, dst, dex = sys.argv[1], sys.argv[2], sys.argv[3]
shutil.copyfile(base, dst)
with zipfile.ZipFile(dst, 'a', compression=zipfile.ZIP_DEFLATED) as z:
    z.write(dex, 'classes.dex')
PY
"$bt"zipalign -p -f 4 "$work/unaligned.apk" "$work/aligned.apk"

# --- 5. 签名（项目平台密钥，与 SystemUI / SystemApp / RRO 同一套） ---------
echo "==> [5/5] 签名"
key_dir="${OPENWSA_PLATFORM_KEY_DIR:-/mnt/f/OpenWsaBuild/a15/keys}"
keystore="${OPENWSA_PLATFORM_KEYSTORE:-$key_dir/openwsa_platform.jks}"
key_alias="${OPENWSA_PLATFORM_KEY_ALIAS:-openwsa_platform}"
key_pass="${OPENWSA_PLATFORM_KEY_PASS:-openwsa}"
mkdir -p "$(dirname "$keystore")"
if [ ! -f "$keystore" ]; then
    # 与 tools/a15/remap_wsa_apks_a15.py 的 ensure_signing_key() 完全一致
    echo "  生成 OpenWSA 平台密钥：$keystore"
    keytool -genkeypair -keystore "$keystore" -storetype PKCS12 \
        -alias "$key_alias" -keyalg RSA -keysize 2048 -validity 10000 \
        -storepass "$key_pass" -keypass "$key_pass" \
        -dname "CN=OpenWSA Platform, OU=Android, O=OpenWsa, L=Local, ST=Local, C=US" >/dev/null 2>&1
fi
"$bt"apksigner sign \
    --ks "$keystore" --ks-pass "pass:$key_pass" --key-pass "pass:$key_pass" \
    --ks-key-alias "$key_alias" \
    --v1-signing-enabled true --v2-signing-enabled true --v3-signing-enabled true \
    --out "$out" "$work/aligned.apk"
"$bt"apksigner verify --print-certs "$out" | sed -n '1,2p' 

echo
echo "完成：$out"
ls -lh "$out"
sha256sum "$out"
cat <<EOF

装机（任选其一）：
  adb -s 127.0.0.1:58526 install -r "$out"
  或把 APK 放进 guest/a11y/apks/ 后跑 build_and_deploy_a11y.sh / scripts/Install-OpenWsaScreenReader.ps1
EOF
