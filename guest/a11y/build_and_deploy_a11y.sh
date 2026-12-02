#!/usr/bin/env bash
# 构建（可选）并把无障碍 APK 打进 OpenWsa 的 system.vhdx（WSL / Linux，需 root）。
#
# 语音桥 APK 不存在且本机有 Android SDK/JDK 时，会先调用 ./build_tts_engine.sh 编出来；
# 没有工具链就跳过这一步，用已经抓好的 TalkBack + eSpeak 继续部署。
#
#   sudo ./build_and_deploy_a11y.sh /mnt/d/OpenWSA/system.vhdx
#   sudo ./build_and_deploy_a11y.sh /mnt/d/OpenWSA/system.vhdx -o /mnt/d/OpenWSA/system.a11y.vhdx
#
# 依赖：qemu-img（qemu-utils）、e2fsprogs、attr（setfattr）。不修改输入文件。
# 两个 APK 只装到 /system/app（非 priv-app），这样不会触发 Android 9+ 的
# privapp 权限白名单校验，最坏情况也只是少了 WRITE_SECURE_SETTINGS 而不会开机失败。
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
talkback_apk="$here/apks/android-accessibility-suite.apk"
tts_apk="$here/apks/espeak.apk"
tts_bridge_apk="$here/apks/openwsa-tts-engine.apk"

usage() {
    cat >&2 <<'EOF'
用法：sudo build_and_deploy_a11y.sh <system.vhdx> [-o <输出.vhdx>]

  -o  输出文件，默认 <输入名>.a11y.vhdx（绝不覆盖输入）
  -h  显示本帮助
EOF
    exit 1
}

src=""
out=""
while [ $# -gt 0 ]; do
    case "$1" in
        -o) out="${2:-}"; shift 2 ;;
        -h|--help) usage ;;
        -*) echo "未知参数：$1" >&2; usage ;;
        *) src="$1"; shift ;;
    esac
done

[ -n "$src" ] || usage
[ -f "$src" ] || { echo "找不到 $src" >&2; exit 1; }
if [ -z "$out" ]; then
    out="${src%.vhdx}.a11y.vhdx"
fi
[ "$out" != "$src" ] || { echo "输出文件不能等于输入文件" >&2; exit 1; }
[ -e "$out" ] && { echo "输出文件已存在：$out（先移走或改名）" >&2; exit 1; }

[ "$(id -u)" -eq 0 ] || { echo "需要 root：sudo $0 ..." >&2; exit 1; }
for tool in qemu-img e2fsck resize2fs mount umount setfattr sha256sum; do
    command -v "$tool" >/dev/null 2>&1 || { echo "缺少工具：$tool" >&2; exit 1; }
done
# 语音桥 APK 缺失时先尝试构建（缺工具链则跳过，不阻断只带 TalkBack/eSpeak 的部署）
if [ ! -f "$tts_bridge_apk" ] && [ -x "$here/build_tts_engine.sh" ] && command -v javac >/dev/null 2>&1; then
    echo "==> 语音桥 APK 不存在，先构建"
    "$here/build_tts_engine.sh" || echo "  警告：语音桥构建失败，本次只带 TalkBack/eSpeak" >&2
fi

[ -f "$talkback_apk" ] || { echo "缺少 $talkback_apk，先运行 ./prepare_screen_reader_apks.sh" >&2; exit 1; }
[ -f "$tts_apk" ] || { echo "缺少 $tts_apk，先运行 ./prepare_screen_reader_apks.sh" >&2; exit 1; }

work=$(mktemp -d "${TMPDIR:-/tmp}/openwsa-a11y.XXXXXX")
img="$work/system.img"
mnt="$work/mnt"
mkdir -p "$mnt"
mounted=0

cleanup() {
    if [ "$mounted" -eq 1 ]; then
        sync || true
        umount "$mnt" || true
    fi
    rm -rf "$work"
}
trap cleanup EXIT

label_file() {
    # Android 需要 system_file 标签，否则 SELinux 在 enforcing 下拒绝读取
    setfattr -n security.selinux -v "u:object_r:system_file:s0" "$1" 2>/dev/null \
        || chcon u:object_r:system_file:s0 "$1" 2>/dev/null \
        || echo "  警告：无法写 SELinux 标签（$1），enforcing 下可能读不到" >&2
}

echo "==> [1/5] VHDX -> raw"
qemu-img convert -f vhdx -O raw "$src" "$img"

echo "==> [2/5] 扩容 + 文件系统检查"
truncate -s +96M "$img"
e2fsck -f -p "$img" || true
resize2fs "$img"

echo "==> [3/5] 挂载并写入 APK"
mount -o loop,rw "$img" "$mnt"
mounted=1

install -d -m 0755 -o 0 -g 0 "$mnt/system/app/OpenWsaA11ySuite"
install -m 0644 -o 0 -g 0 "$talkback_apk" "$mnt/system/app/OpenWsaA11ySuite/android-accessibility-suite.apk"
install -d -m 0755 -o 0 -g 0 "$mnt/system/app/OpenWsaTtsEspeak"
install -m 0644 -o 0 -g 0 "$tts_apk" "$mnt/system/app/OpenWsaTtsEspeak/espeak.apk"
if [ -f "$tts_bridge_apk" ]; then
    install -d -m 0755 -o 0 -g 0 "$mnt/system/app/OpenWsaTtsBridge"
    install -m 0644 -o 0 -g 0 "$tts_bridge_apk" "$mnt/system/app/OpenWsaTtsBridge/openwsa-tts-engine.apk"
    label_file "$mnt/system/app/OpenWsaTtsBridge"
    label_file "$mnt/system/app/OpenWsaTtsBridge/openwsa-tts-engine.apk"
else
    echo "  提示：未找到 openwsa-tts-engine.apk（先跑 build_tts_engine.sh），本次只带 eSpeak" >&2
fi
label_file "$mnt/system/app/OpenWsaA11ySuite"
label_file "$mnt/system/app/OpenWsaA11ySuite/android-accessibility-suite.apk"
label_file "$mnt/system/app/OpenWsaTtsEspeak"
label_file "$mnt/system/app/OpenWsaTtsEspeak/espeak.apk"
ls -l "$mnt/system/app/OpenWsaA11ySuite" "$mnt/system/app/OpenWsaTtsEspeak"

sync
umount "$mnt"
mounted=0

echo "==> [4/5] 收缩文件系统"
e2fsck -f -p "$img" || true
resize2fs -M "$img" || true

echo "==> [5/5] raw -> VHDX（动态扩展）"
qemu-img convert -f raw -O vhdx -o subformat=dynamic "$img" "$out"

echo
echo "完成：$out"
ls -lh "$out"
sha256sum "$out"
cat <<EOF

下一步：
  1. 用 OpenWsaRecovery 刷入新的 system 分区（或在 fastbootd 里
     fastboot -s tcp:127.0.0.1:5554 flash system $out）。
  2. 开机后确认组件已就位：
     adb -s 127.0.0.1:58526 shell pm list packages | findstr /i "talkback espeak"
  3. 打开 Windows 屏幕阅读器（Narrator / NVDA），OpenWsa 会自动启用 TalkBack。
     想立刻手工启用可跑：powershell -ExecutionPolicy Bypass -File scripts/Install-OpenWsaScreenReader.ps1
     （APK 已在镜像里时该脚本只会写设置并打印核对结果）
EOF
