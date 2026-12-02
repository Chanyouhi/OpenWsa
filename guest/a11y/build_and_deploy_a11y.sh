#!/usr/bin/env bash
# 构建（可选）并把无障碍组件放进 OpenWsa 镜像的分区里。
#
#   TalkBack         -> <product>/priv-app/OpenWsaTalkBack/        （与官方 WSA 一致：/product 分区）
#   语音桥 + eSpeak   -> <system_ext>/app/OpenWsaTtsBridge、OpenWsaTtsEspeak（与仓库现有 system_ext 组件一致）
#
# 没有 --product 时 TalkBack 退到 system_ext/priv-app，再没有就退到 system/priv-app；
# 没有 --system-ext 时语音组件退到 system/app。所有文件 0644、0:0、SELinux u:object_r:system_file:s0。
# 语音桥 APK 不存在且本机有 Android SDK/JDK 时，会先调用 ./build_tts_engine.sh 编出来。
#
#   sudo ./build_and_deploy_a11y.sh --system system.vhdx --system-ext system_ext.vhdx --product product.vhdx
#   sudo ./build_and_deploy_a11y.sh --system system.vhdx -o /mnt/d/OpenWSA/a11y_out
#
# 依赖：qemu-img、e2fsprogs、attr（setfattr）。不修改输入文件，输出到 -o 目录或输入文件旁边。
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
talkback_apk="$here/apks/android-accessibility-suite.apk"
tts_apk="$here/apks/espeak.apk"
tts_bridge_apk="$here/apks/openwsa-tts-engine.apk"

# priv-app 白名单只对「签名/特权」权限有意义；TalkBack 17.1.0 一个都不请求，这里仍按 AOSP 的集合取交集，
# 换成别的版本或自备 product 版时不会漏。
readonly PRIVILEGED_PERMS=(
    android.permission.WRITE_SECURE_SETTINGS
    android.permission.WRITE_MEDIA_STORAGE
    android.permission.MANAGE_ACCESSIBILITY
    android.permission.MANAGE_USERS
    android.permission.INTERACT_ACROSS_USERS
    android.permission.INTERACT_ACROSS_USERS_FULL
    android.permission.STATUS_BAR
    android.permission.STATUS_BAR_SERVICE
    android.permission.DEVICE_POWER
    android.permission.INJECT_EVENTS
    android.permission.READ_LOGS
    android.permission.DUMP
    android.permission.INSTALL_PACKAGES
    android.permission.DELETE_PACKAGES
    android.permission.CAPTURE_AUDIO_OUTPUT
    android.permission.KILL_ALL_BACKGROUND_PROCESSES
)

usage() {
    cat >&2 <<'EOF'
用法：sudo build_and_deploy_a11y.sh [--system <system.vhdx>] [--system-ext <system_ext.vhdx>]
                                    [--product <product.vhdx>] [-o <输出目录>]
                                    [--product-talkback-apk <apk>] [--no-sign] [--no-build]

  --system / --system-ext / --product  要打补丁的分区镜像，至少给一个
  -o                                   输出目录，默认与输入文件同目录（文件名加 .a11y 后缀）
  --product-talkback-apk               改用这份 TalkBack（例如 WSA 镜像里 product 签名的那份）
  --no-sign                            只拷贝 APK，不重签（默认用平台密钥重签）
  --no-build                           语音桥 APK 缺失时不要尝试构建

签名与仓库其它组件一致：openwsa_platform.jks / 别名 openwsa_platform / 口令 openwsa，默认密钥目录
/mnt/f/OpenWsaBuild/a15/keys；可用 OPENWSA_PLATFORM_KEY_DIR、OPENWSA_PLATFORM_KEYSTORE、
OPENWSA_PLATFORM_KEY_ALIAS、OPENWSA_PLATFORM_KEY_PASS 覆盖。密钥不存在时按 tools/a15 的同一参数生成。
  -h                                   显示本帮助

放置规则（与官方 WSA / 仓库现有组件一致）：
  TalkBack        --product > --system-ext > --system，目录 priv-app/OpenWsaTalkBack/
  语音桥           --system-ext > --system，目录 priv-app/OpenWsaTtsBridge/（系统权限，默认 privapp 白名单）
  eSpeak          --system-ext > --system，目录 app/OpenWsaTtsEspeak/
  所有文件 0644、属主 0:0、SELinux 标签 u:object_r:system_file:s0；需要时自动写 privapp 白名单
EOF
    exit 1
}

system_img=""
system_ext_img=""
product_img=""
out_dir=""
platform_key=""
platform_key_alias=""
platform_key_pass="__unset__"
product_talkback_apk=""
do_build=1
do_sign=1

while [ $# -gt 0 ]; do
    case "$1" in
        -s|--system) system_img="${2:-}"; shift 2 ;;
        -x|--system-ext) system_ext_img="${2:-}"; shift 2 ;;
        -p|--product) product_img="${2:-}"; shift 2 ;;
        -o|--out-dir) out_dir="${2:-}"; shift 2 ;;
        --product-talkback-apk) product_talkback_apk="${2:-}"; shift 2 ;;
        --platform-key) platform_key="${2:-}"; shift 2 ;;
        --platform-key-alias) platform_key_alias="${2:-}"; shift 2 ;;
        --platform-key-pass) platform_key_pass="${2:-}"; shift 2 ;;
        --no-sign) do_sign=0; shift ;;
        --no-build) do_build=0; shift ;;
        -h|--help) usage ;;
        -*) echo "未知参数：$1" >&2; usage ;;
        *) system_img="$1"; shift ;;   # 兼容旧的「直接给一个 system.vhdx」
    esac
done

[ -n "$system_img$system_ext_img$product_img" ] || usage
for img in "$system_img" "$system_ext_img" "$product_img"; do
    [ -z "$img" ] || [ -f "$img" ] || { echo "找不到 $img" >&2; exit 1; }
done
[ "$(id -u)" -eq 0 ] || { echo "需要 root：sudo $0 ..." >&2; exit 1; }
for tool in qemu-img e2fsck resize2fs mount umount setfattr sha256sum; do
    command -v "$tool" >/dev/null 2>&1 || { echo "缺少工具：$tool" >&2; exit 1; }
done

# Android build-tools 只用于「读清单权限」和「可选重签」，没有也能部署。
bt_dir=""
sdk="${ANDROID_SDK_ROOT:-${ANDROID_HOME:-}}"
if [ -z "$sdk" ]; then
    for c in /root/Android/Sdk "$HOME/Android/Sdk" /opt/android-sdk; do
        [ -d "$c" ] && sdk="$c" && break
    done
fi
if [ -n "$sdk" ]; then
    bt_dir=$(ls -d "$sdk"/build-tools/*/ 2>/dev/null | sort -V | tail -1)
    bt_dir="${bt_dir:-}"
fi

# ---- 签名：与仓库其它组件同一套平台密钥 ----------------------------------
key_dir="${OPENWSA_PLATFORM_KEY_DIR:-/mnt/f/OpenWsaBuild/a15/keys}"
[ -z "$platform_key" ] && platform_key="${OPENWSA_PLATFORM_KEYSTORE:-$key_dir/openwsa_platform.jks}"
[ -z "$platform_key_alias" ] && platform_key_alias="${OPENWSA_PLATFORM_KEY_ALIAS:-openwsa_platform}"
[ "$platform_key_pass" = "__unset__" ] && platform_key_pass="${OPENWSA_PLATFORM_KEY_PASS:-openwsa}"

if [ "$do_sign" -eq 1 ]; then
    [ -n "$bt_dir" ] && [ -x "${bt_dir}apksigner" ] || { echo "重签需要 Android SDK 的 apksigner（或加 --no-sign）" >&2; exit 1; }
    command -v keytool >/dev/null 2>&1 || { echo "缺少 keytool（JDK）" >&2; exit 1; }
    if [ ! -f "$platform_key" ]; then
        mkdir -p "$(dirname "$platform_key")"
        echo "==> 生成 OpenWSA 平台密钥：$platform_key"
        keytool -genkeypair -keystore "$platform_key" -storetype PKCS12 \
            -alias "$platform_key_alias" -keyalg RSA -keysize 2048 -validity 10000 \
            -storepass "$platform_key_pass" -keypass "$platform_key_pass" \
            -dname "CN=OpenWSA Platform, OU=Android, O=OpenWsa, L=Local, ST=Local, C=US" >/dev/null 2>&1
    fi
fi

# ---- 可选：先编语音桥 APK --------------------------------------------------
if [ "$do_build" -eq 1 ] && [ ! -f "$tts_bridge_apk" ] && [ -x "$here/build_tts_engine.sh" ] \
   && command -v javac >/dev/null 2>&1; then
    echo "==> 语音桥 APK 不存在，先构建"
    "$here/build_tts_engine.sh" || echo "  警告：语音桥构建失败，本次只带 TalkBack/eSpeak" >&2
fi

# ---- 载荷检查 --------------------------------------------------------------
tb_apk="$talkback_apk"
if [ -n "$product_talkback_apk" ]; then
    [ -f "$product_talkback_apk" ] || { echo "找不到 --product-talkback-apk $product_talkback_apk" >&2; exit 1; }
    tb_apk="$product_talkback_apk"
fi
[ -f "$tb_apk" ] || { echo "缺少 TalkBack APK，先运行 ./prepare_screen_reader_apks.sh（或用 --product-talkback-apk）" >&2; exit 1; }
[ -f "$tts_apk" ] || { echo "缺少 eSpeak APK，先运行 ./prepare_screen_reader_apks.sh" >&2; exit 1; }

work_root=$(mktemp -d "${TMPDIR:-/tmp}/openwsa-a11y.XXXXXX")
mounted=""
cleanup() {
    if [ -n "$mounted" ]; then
        sync || true
        umount "$mounted" || true
    fi
    rm -rf "$work_root"
}
trap cleanup EXIT

apk_package() { # $1 = APK -> 包名
    local apk="$1"
    if [ -n "$bt_dir" ] && [ -x "${bt_dir}aapt2" ]; then
        local name
        name=$("${bt_dir}aapt2" dump badging "$apk" 2>/dev/null | sed -n "s/^package: name='\([^']*\)'.*/\1/p" | head -1)
        if [ -n "$name" ]; then
            echo "$name"
            return 0
        fi
    fi
    case "$(basename "$apk")" in
        android-accessibility-suite.apk) echo "com.google.android.marvin.talkback" ;;
        *talkback*|*TalkBack*) echo "com.google.android.accessibility.talkback" ;;
        *) basename "$apk" .apk ;;
    esac
}

resign() { # $1 = 源 APK，$2 = 临时名；--no-sign 时原样返回
    local src="$1" tag="$2"
    local dst="$work_root/$tag.apk"
    if [ "$do_sign" -eq 0 ]; then
        echo "$src"
        return 0
    fi
    "${bt_dir}apksigner" sign \
        --ks "$platform_key" --ks-pass "pass:$platform_key_pass" --key-pass "pass:$platform_key_pass" \
        --ks-key-alias "$platform_key_alias" \
        --v1-signing-enabled true --v2-signing-enabled true --v3-signing-enabled true \
        --out "$dst" "$src" >/dev/null
    "${bt_dir}apksigner" verify "$dst" >/dev/null
    echo "  已用 $(basename "$platform_key") 重签 $(basename "$src")" >&2
    echo "$dst"
}

selinux_file() {
    setfattr -n security.selinux -v "u:object_r:system_file:s0" "$1" 2>/dev/null \
        || chcon u:object_r:system_file:s0 "$1" 2>/dev/null \
        || echo "  警告：无法写 SELinux 标签（$1），enforcing 下可能读不到" >&2
}

# 分区根目录形态不统一（system 镜像里有 system/ 前缀，system_ext 镜像直接是 overlay/、framework/），
# 按现有目录判断前缀，避免写到错误层级。
root_prefix() { # $1 = 挂载点，$2 = 期望分区名
    local mnt="$1" want="$2"
    if [ -d "$mnt/$want" ] && [ ! -d "$mnt/app" ] && [ ! -d "$mnt/priv-app" ] && [ ! -d "$mnt/etc" ]; then
        echo "$want"
    elif [ -d "$mnt/app" ] || [ -d "$mnt/priv-app" ] || [ -d "$mnt/framework" ] || [ -d "$mnt/etc" ]; then
        echo ""
    else
        echo "$want"
    fi
}

privapp_allowlist() { # $1 = APK，$2 = etc/permissions 目录，$3 = 包名
    local apk="$1" dest_dir="$2" pkg="$3"
    if [ -z "$bt_dir" ] || [ ! -x "${bt_dir}aapt2" ]; then
        echo "  提示：没有 aapt2，跳过 privapp 白名单检查（$pkg）" >&2
        return 0
    fi
    local declared="" perm allowed=()
    if [ -n "$bt_dir" ] && [ -x "${bt_dir}aapt2" ]; then
        declared=$("${bt_dir}aapt2" dump permissions "$apk" 2>/dev/null | sed -n "s/^uses-permission: name='\(.*\)'.*/\1/p")
        for perm in "${PRIVILEGED_PERMS[@]}"; do
            if printf '%s\n' "$declared" | grep -qx "$perm"; then
                allowed+=("$perm")
            fi
        done
    fi
    install -d -m 0755 -o 0 -g 0 "$dest_dir"
    local xml="$dest_dir/privapp-permissions-$pkg.xml"
    {
        echo '<?xml version="1.0" encoding="utf-8"?>'
        echo '<permissions>'
        if [ "${#allowed[@]}" -eq 0 ]; then
            echo "    <!-- $pkg requests no signature/privileged permission on this build -->"
        else
            echo "    <privapp-permissions package=\"$pkg\">"
            for perm in "${allowed[@]}"; do
                echo "        <permission name=\"$perm\" />"
            done
            echo '    </privapp-permissions>'
        fi
        echo '</permissions>'
    } > "$xml"
    chmod 0644 "$xml"
    chown 0:0 "$xml"
    selinux_file "$xml"
    echo "  privapp 白名单 -> $(basename "$xml")（${#allowed[@]} 项）"
}

install_apk() { # $1 = APK，$2 = app 或 priv-app 父目录，$3 = 目录名，$4 = 文件名
    local apk="$1" parent="$2" dirname="$3" filename="$4"
    install -d -m 0755 -o 0 -g 0 "$parent/$dirname"
    install -m 0644 -o 0 -g 0 "$apk" "$parent/$dirname/$filename"
    selinux_file "$parent/$dirname"
    selinux_file "$parent/$dirname/$filename"
    echo "  写入 $(basename "$parent")/$dirname/$filename"
}

patch_image() { # $1 = 输入镜像，$2 = 输出镜像，$3 = 回调，$4 = 分区名
    local src="$1" dst="$2" callback="$3" kind="$4"
    local tmp="$work_root/$(basename "$dst" .vhdx)"
    mkdir -p "$tmp/mnt"
    echo "==> [$kind] $src -> $dst"
    qemu-img convert -f vhdx -O raw "$src" "$tmp/raw.img"
    truncate -s +96M "$tmp/raw.img"
    e2fsck -f -p "$tmp/raw.img" || true
    resize2fs "$tmp/raw.img"
    mount -o loop,rw "$tmp/raw.img" "$tmp/mnt"
    mounted="$tmp/mnt"
    "$callback" "$tmp/mnt" "$kind"
    sync
    umount "$tmp/mnt"
    mounted=""
    e2fsck -f -p "$tmp/raw.img" || true
    resize2fs -M "$tmp/raw.img" || true
    qemu-img convert -f raw -O vhdx -o subformat=dynamic "$tmp/raw.img" "$dst"
}

deploy_talkback() { # $1 = 挂载点，$2 = 分区名
    local mnt="$1" kind="$2" prefix pkg signed
    prefix=$(root_prefix "$mnt" "$kind")
    pkg=$(apk_package "$tb_apk")
    signed=$(resign "$tb_apk" "talkback")
    install_apk "$signed" "$mnt/${prefix:+$prefix/}priv-app" "OpenWsaTalkBack" "OpenWsaTalkBack.apk"
    privapp_allowlist "$tb_apk" "$mnt/${prefix:+$prefix/}etc/permissions" "$pkg"
}

deploy_tts() { # $1 = 挂载点，$2 = 分区名
    local mnt="$1" kind="$2" prefix priv_dir app_dir signed
    prefix=$(root_prefix "$mnt" "$kind")
    priv_dir="$mnt/${prefix:+$prefix/}priv-app"
    app_dir="$mnt/${prefix:+$prefix/}app"
    if [ -f "$tts_bridge_apk" ]; then
        signed=$(resign "$tts_bridge_apk" "tts-bridge")
        install_apk "$signed" "$priv_dir" "OpenWsaTtsBridge" "OpenWsaTtsBridge.apk"
        privapp_allowlist "$tts_bridge_apk" "$mnt/${prefix:+$prefix/}etc/permissions" "$(apk_package "$tts_bridge_apk")"
    else
        echo "  提示：未找到 openwsa-tts-engine.apk（先跑 build_tts_engine.sh），本次只带 TalkBack/eSpeak" >&2
    fi
    signed=$(resign "$tts_apk" "espeak")
    install_apk "$signed" "$app_dir" "OpenWsaTtsEspeak" "OpenWsaTtsEspeak.apk"
}

deploy_all() { # 同一个分区既放 TalkBack 又放语音组件（没有 --product 时）
    deploy_talkback "$1" "$2"
    deploy_tts "$1" "$2"
}

out_name() { # $1 = 输入镜像
    local base
    base=$(basename "$1" .vhdx)
    if [ -n "$out_dir" ]; then
        echo "$out_dir/$base.a11y.vhdx"
    else
        echo "$(dirname "$1")/$base.a11y.vhdx"
    fi
}

[ -z "$out_dir" ] || mkdir -p "$out_dir"

# ---- 计划 ----------------------------------------------------------------
produced=()

if [ -n "$product_img" ]; then
    # WSA 的位置：TalkBack 在 /product
    patch_image "$product_img" "$(out_name "$product_img")" deploy_talkback "product"
    produced+=("$(out_name "$product_img")")
    if [ -n "$system_ext_img" ]; then
        patch_image "$system_ext_img" "$(out_name "$system_ext_img")" deploy_tts "system_ext"
        produced+=("$(out_name "$system_ext_img")")
    elif [ -n "$system_img" ]; then
        patch_image "$system_img" "$(out_name "$system_img")" deploy_tts "system"
        produced+=("$(out_name "$system_img")")
    else
        echo "错误：没有 --system 或 --system-ext 可以放语音组件" >&2
        exit 1
    fi
elif [ -n "$system_ext_img" ]; then
    echo "提示：未给 --product，TalkBack 放进 system_ext/priv-app" >&2
    patch_image "$system_ext_img" "$(out_name "$system_ext_img")" deploy_all "system_ext"
    produced+=("$(out_name "$system_ext_img")")
elif [ -n "$system_img" ]; then
    echo "提示：未给 --product / --system-ext，TalkBack 与语音组件都放进 system" >&2
    patch_image "$system_img" "$(out_name "$system_img")" deploy_all "system"
    produced+=("$(out_name "$system_img")")
fi

echo
echo "==> 完成"
for out in "${produced[@]}"; do
    echo "  $out"
done
cat <<'EOF'

刷入：OpenWsaRecovery 选对应分区的 .vhdx，或
      fastboot -s tcp:127.0.0.1:5554 flash product <输出的 product .vhdx>

开机确认：
      adb -s 127.0.0.1:58526 shell pm list packages | findstr /i "talkback espeak"
      adb -s 127.0.0.1:58526 shell settings get secure tts_default_synth   # 期望 org.openwsa.tts
      打开 Windows 屏幕阅读器（Narrator / NVDA），或按 Win+Ctrl+T 手动开关 Android 阅读器
EOF
