#!/usr/bin/env bash
# 构建 OpenWsa 语音桥 Android TTS 引擎 APK（纯 Java，无原生库）。
#
#   ./build_tts_engine.sh                 # 输出到 ./apks/openwsa-tts-engine.apk
#   ./build_tts_engine.sh -o /tmp/x.apk   # 指定输出
#
# 需要：Android SDK（aapt2 / d8 / apksigner / android.jar）、JDK 17+、keytool。
# SDK 路径按环境变量 ANDROID_SDK_ROOT / ANDROID_HOME，或 /root/Android/Sdk 自动探测。
# 签名用一次性自签密钥，默认放 guest/a11y/.keys/（已在 .gitignore 里），因为它只是装进自己的客机。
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

# --- 5. 签名 ---------------------------------------------------------------
echo "==> [5/5] 签名"
keystore_dir="${OPENWSA_A11Y_KEYSTORE_DIR:-$here/.keys}"
keystore="$keystore_dir/openwsa-a11y.jks"
storepass="openwsa-a11y"
mkdir -p "$keystore_dir"
if [ ! -f "$keystore" ]; then
    echo "  生成一次性签名密钥：$keystore"
    keytool -genkeypair -keystore "$keystore" -storetype PKCS12 \
        -alias openwsa-a11y -keyalg RSA -keysize 2048 -validity 10000 \
        -storepass "$storepass" -keypass "$storepass" \
        -dname "CN=OpenWsa A11y, O=OpenWsa, C=CN" >/dev/null 2>&1
fi
"$bt"apksigner sign \
    --ks "$keystore" --ks-pass "pass:$storepass" --key-pass "pass:$storepass" \
    --ks-key-alias openwsa-a11y \
    --v1-signing-enabled true --v2-signing-enabled true --v3-signing-enabled true \
    --out "$out" "$work/aligned.apk"
"$bt"apksigner verify --print-certs "$out" | head -3

echo
echo "完成：$out"
ls -lh "$out"
sha256sum "$out"
cat <<EOF

装机（任选其一）：
  adb -s 127.0.0.1:58526 install -r "$out"
  或把 APK 放进 guest/a11y/apks/ 后跑 build_and_deploy_a11y.sh / scripts/Install-OpenWsaScreenReader.ps1
EOF
