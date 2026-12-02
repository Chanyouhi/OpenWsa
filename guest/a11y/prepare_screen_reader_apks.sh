#!/usr/bin/env bash
# 下载 OpenWsa 屏幕阅读器（TalkBack + eSpeak TTS 引擎）所需的两份 APK，并校验 SHA-256。
#
#   ./prepare_screen_reader_apks.sh            # 下载到 ./apks/（已存在且校验通过则跳过）
#   ./prepare_screen_reader_apks.sh --force    # 强制重新下载
#
# 国内网络若访问 Aptoide / F-Droid 缓慢，可先设置代理：HTTPS_PROXY=http://127.0.0.1:7890 ./prepare_screen_reader_apks.sh
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
out="$here/apks"
force=0
[ "${1:-}" = "--force" ] && force=1
mkdir -p "$out"

# --- 组件定义（修改变量前请同步 guest/a11y/README.md） -------------------------
TALKBACK_FILE="android-accessibility-suite.apk"
TALKBACK_URL="https://pool.apk.aptoide.com/appupdater/com-google-android-marvin-talkback-60236136-77236154-3ab893b1bb08e9b7ad742e2f9c64d160.apk"
TALKBACK_SHA="415167eff069ce70d50b10573f778b32da3eb84e0588923920fbef4f9c36fe5a"

ESPEAK_FILE="espeak.apk"
ESPEAK_URL="https://f-droid.org/repo/com.reecedunn.espeak_22.apk"
ESPEAK_SHA="0a7822fec54d7f7ae759ffedc9afeaa77f809587b171fb2101998787821ec790"

# --- 工具函数 ---------------------------------------------------------------
sha256_of() {
    if command -v sha256sum >/dev/null 2>&1; then
        sha256sum "$1" | awk '{print tolower($1)}'
    elif command -v shasum >/dev/null 2>&1; then
        shasum -a 256 "$1" | awk '{print tolower($1)}'
    else
        echo "需要 sha256sum 或 shasum" >&2
        exit 1
    fi
}

fetch() {
    local file="$1" url="$2" want="$3" dest="$out/$1"

    if [ -f "$dest" ] && [ "$force" -eq 0 ]; then
        if [ "$(sha256_of "$dest")" = "$want" ]; then
            echo "  [ok] $file 已存在且校验通过"
            return 0
        fi
        echo "  [!!] $file 校验失败，重新下载"
        rm -f "$dest"
    fi

    echo "  [..] 下载 $file"
    echo "       $url"
    if ! curl -fL --retry 3 --retry-delay 2 -m 600 -o "$dest.part" "$url"; then
        rm -f "$dest.part"
        echo "  [ERR] 下载失败：$url" >&2
        return 1
    fi
    local got
    got=$(sha256_of "$dest.part")
    if [ "$got" != "$want" ]; then
        mv -f "$dest.part" "$dest.bad"
        echo "  [ERR] SHA-256 不匹配" >&2
        echo "        期望 $want" >&2
        echo "        实际 $got（文件已留作 $file.bad 供排查）" >&2
        return 1
    fi
    mv -f "$dest.part" "$dest"
    echo "  [ok] $file 校验通过 ($want)"
}

# --- 主流程 -----------------------------------------------------------------
echo "==> 目标目录：$out"
fail=0
fetch "$TALKBACK_FILE" "$TALKBACK_URL" "$TALKBACK_SHA" || fail=1
fetch "$ESPEAK_FILE" "$ESPEAK_URL" "$ESPEAK_SHA" || fail=1

if [ "$fail" -ne 0 ]; then
    cat >&2 <<'EOF'

有文件没拿到。常见原因与处理：
  * Aptoide 的直链会随其上架版本变化：到 https://en.aptoide.com/app 搜
    "Android Accessibility Suite"，用 curl 拿到新的 file.path，再更新本脚本的
    TALKBACK_URL 与 TALKBACK_SHA（下载后用 sha256sum 计算）。
  * 只接受 Google 原始签名的包，下载后务必复核：
        apksigner verify --print-certs apks/android-accessibility-suite.apk
    期望 CN=Google Eyes-Free Project（SHA-256 7b5ad55180a48a1f30f35377c0f9e5f911bf942fb4cf83eba255a0ebf580beef）。
  * F-Droid 的 eSpeak 版本号会上升，替换为 https://f-droid.org/repo/com.reecedunn.espeak_<versionCode>.apk。
EOF
    exit 1
fi

echo "==> 完成。下一步："
echo "    Windows 装机： powershell -ExecutionPolicy Bypass -File <repo>/scripts/Install-OpenWsaScreenReader.ps1"
echo "    打进镜像：     sudo \"$here/build_and_deploy_a11y.sh\" <system.vhdx> -o <out.vhdx>"
