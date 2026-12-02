#!/usr/bin/env bash
# 下载 Tolk（boz700908/tolk，滚动更新的 release-build）并解出 x64 运行时所需的文件。
#
#   ./prepare_tolk.sh            # 下载并解到 ./tolk/x64/
#   ./prepare_tolk.sh --force    # 强制重新下载
#
# 故意不做哈希校验：这份 Tolk 是滚动发布（tag release-build 被反复覆盖），
# 固定 SHA-256 只会天天报错。来源固定为 Tolk 的 LGPL fork（直接上游 qt06/tolk，
# 原始上游 dkager/tolk）的 latest 发布：
#   https://github.com/boz700908/tolk/releases/latest/download/tolk.zip
# 需要可复现的构建时改用当前版本的固定地址：
#   https://github.com/boz700908/tolk/releases/download/release-build/tolk.zip
# 下载后会写 ./tolk/SOURCE.txt 记录来源 URL、时间与文件清单，便于回溯。
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
out="$here/tolk"
url="https://github.com/boz700908/tolk/releases/latest/download/tolk.zip"
force=0
[ "${1:-}" = "--force" ] && force=1

for tool in curl unzip; do
    command -v "$tool" >/dev/null 2>&1 || { echo "缺少工具：$tool" >&2; exit 1; }
done

if [ "$force" -eq 0 ] && [ -f "$out/x64/Tolk.dll" ]; then
    echo "[ok] 已存在 $out/x64/Tolk.dll（要刷新请加 --force）"
else
    work=$(mktemp -d "${TMPDIR:-/tmp}/openwsa-tolk.XXXXXX")
    trap 'rm -rf "$work"' EXIT

    echo "==> 下载 Tolk（滚动发布，不校验哈希）"
    echo "    $url"
    if ! curl -fL --retry 3 --retry-delay 2 -m 900 -o "$work/tolk.zip" "$url"; then
        echo "[ERR] 下载失败：$url" >&2
        echo "      确认仓库 boz700908/tolk 的 latest 发布里仍有 tolk.zip" >&2
        exit 1
    fi
    zip_size=$(wc -c < "$work/tolk.zip" | tr -d ' ')

    echo "==> 解出 x64/Release（只需要运行期 DLL，丢掉 .exp/.lib 链接器产物）"
    unzip -o -q "$work/tolk.zip" 'x64/Release/*' -d "$work/unpacked"
    src="$work/unpacked/x64/Release"
    [ -d "$src" ] || { echo "[ERR] 压缩包里没有 x64/Release" >&2; exit 1; }

    rm -rf "$out/x64"
    mkdir -p "$out/x64"
    cp -f "$src"/*.dll "$src"/*.conf "$src"/*.ini "$out/x64/" 2>/dev/null || true
    [ -f "$out/x64/Tolk.dll" ] || { echo "[ERR] 解包后没有 Tolk.dll" >&2; exit 1; }

    {
        echo "source: $url"
        echo "fetched_utc: $(date -u +%Y-%m-%dT%H:%M:%SZ)"
        echo "zip_bytes: $zip_size"
        echo "note: rolling release, no hash pinning by design"
        echo "files:"
        (cd "$out/x64" && ls -1)
    } > "$out/SOURCE.txt"
fi

echo
echo "==> 完成：$out/x64"
ls -1 "$out/x64" | tr '\n' ' '
echo
echo "    Windows 侧落位（放到 WsaClient.exe 旁边的 Tolk 目录）："
echo "    powershell -ExecutionPolicy Bypass -File <repo>/scripts/Install-OpenWsaTolk.ps1 -WsaDir <OpenWsa install folder>"
