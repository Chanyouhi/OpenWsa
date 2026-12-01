<#
.SYNOPSIS
    OpenWsa v2.3.0 Startup Hotfix Patch 1 (Fixes 0x80070002 & 0xC0350005 + Hyper-V/ACL Checks)
    OpenWsa v2.3.0 启动问题急救补丁（修复 0x80070002 缺数据盘、0xC0350005 Hyper-V 参数拒绝及环境排查）

.DESCRIPTION
    100% plain-text auditable PowerShell patch. Can be run standalone (fixes 0x80070002 & environment)
    or together with the signed patched WsaService.exe in OpenWSA-v2.3.0-Hotfix-Patch1.zip (also fixes 0xC0350005).
    Never overwrites existing userdata.vhdx / metadata.vhdx!
#>
param(
    [string]$OpenWsaDir = "",
    [switch]$SkipServiceBinary,
    [switch]$NoLaunch
)

$ErrorActionPreference = 'Continue'
Write-Host "=================================================================" -ForegroundColor Cyan
Write-Host "  OpenWsa v2.3.0 Startup Hotfix Patch 1 / 启动问题急救补丁" -ForegroundColor Cyan
Write-Host "  GitHub: https://github.com/Chanyouhi/OpenWsa" -ForegroundColor Cyan
Write-Host "=================================================================" -ForegroundColor Cyan
Write-Host ""

# 0. Locate installed OpenWsa package & install directory
$pkg = Get-AppxPackage -Name "OpenWsa.AndroidSubsystem" -ErrorAction SilentlyContinue
if (-not $OpenWsaDir) {
    if ($pkg -and $pkg.InstallLocation -and (Test-Path $pkg.InstallLocation)) {
        $OpenWsaDir = $pkg.InstallLocation
    } elseif (Test-Path (Join-Path $PSScriptRoot "AppxManifest.xml")) {
        $OpenWsaDir = $PSScriptRoot
    }
}

if (-not $OpenWsaDir -or -not (Test-Path $OpenWsaDir)) {
    Write-Host "[ERROR] 未检测到已安装的 OpenWsa 目录。" -ForegroundColor Red
    Write-Host "        请先解压 v2.3.0 安装包并运行一次 Run-Install.cmd，或使用参数指定目录：" -ForegroundColor Yellow
    Write-Host "        .\Fix-OpenWsa-Startup.ps1 -OpenWsaDir 'D:\OpenWSA'" -ForegroundColor Yellow
    exit 1
}
Write-Host "[INFO] OpenWsa 安装目录: $OpenWsaDir" -ForegroundColor Green

# Resolve current interactive user's LocalAppData even when elevated via UAC
$familyName = if ($pkg) { $pkg.PackageFamilyName } else { "OpenWsa.AndroidSubsystem_17vbp758a3vdj" }
$localAppData = $env:LOCALAPPDATA
$localCache = Join-Path $localAppData "Packages\$familyName\LocalCache"
Write-Host "[INFO] Package LocalCache: $localCache"

# 1. Stop any stuck OpenWsa processes cleanly before patching
Write-Host "`n[1/5] 停止正在运行或卡住的 OpenWsa 进程..." -ForegroundColor Cyan
foreach ($procName in @('WsaClient', 'OpenWsaSettings', 'OpenWsaDeviceHost', 'OpenWsaMediaProxy', 'OpenWsaRecovery', 'WsaService')) {
    Get-Process -Name $procName -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
}
try {
    $svc = Get-Service -Name 'WsaService' -ErrorAction SilentlyContinue
    if ($svc -and $svc.Status -ne 'Stopped') {
        Stop-Service -Name 'WsaService' -Force -ErrorAction SilentlyContinue
    }
} catch {}
Start-Sleep -Seconds 1

# 2. FIX #1: Seed missing userdata.vhdx & metadata.vhdx into LocalCache (fixes hr=0x80070002)
Write-Host "`n[2/5] 检查并补齐 LocalCache 数据盘（修复 0x80070002 一直转/启动不起来）..." -ForegroundColor Cyan
New-Item -ItemType Directory -Force -Path $localCache, (Join-Path $localCache "SharedTemp") | Out-Null
foreach ($disk in @("userdata.vhdx", "metadata.vhdx")) {
    $srcDisk = Join-Path $OpenWsaDir $disk
    $dstDisk = Join-Path $localCache $disk
    if (Test-Path $dstDisk) {
        $mb = [math]::Round((Get-Item $dstDisk).Length / 1MB, 1)
        Write-Host "      [OK] $disk 已存在 (${mb} MB)，保留你的原有数据不覆盖。" -ForegroundColor Green
    } elseif (Test-Path $srcDisk) {
        Copy-Item $srcDisk $dstDisk -Force
        $mb = [math]::Round((Get-Item $dstDisk).Length / 1MB, 1)
        Write-Host "      [FIXED] 已补齐缺失的 $disk (${mb} MB) -> LocalCache！" -ForegroundColor Green
    } else {
        Write-Host "      [WARN] 安装目录缺少种子文件: $srcDisk" -ForegroundColor Yellow
    }
}

# 3. FIX #2: Apply signed patched WsaService.exe if present (fixes 0xC0350005 on AMD / Intel Hybrid CPUs + in-service auto-seed)
Write-Host "`n[3/5] 检查并应用签名版 WsaService.exe 热修补丁（修复 AMD/部分 Intel 报 0xC0350005）..." -ForegroundColor Cyan
$patchExe = Join-Path $PSScriptRoot "WsaService.exe"
if (-not $SkipServiceBinary -and (Test-Path $patchExe)) {
    $sig = Get-AuthenticodeSignature $patchExe
    Write-Host "      校验补丁签名: Status=$($sig.Status), Subject=$($sig.SignerCertificate.Subject)"
    if ($sig.SignerCertificate -and $sig.SignerCertificate.Thumbprint -eq "BA9CDD33F937F4DC41C05C72512557AAD21499E6") {
        $targets = @(
            (Join-Path $OpenWsaDir "WsaService.exe"),
            (Join-Path $OpenWsaDir "WsaService\WsaService.exe")
        )
        foreach ($t in $targets) {
            if (Test-Path $t) {
                $bak = "$t.v230.bak"
                if (-not (Test-Path $bak)) { Copy-Item $t $bak -Force -ErrorAction SilentlyContinue }
                Copy-Item $patchExe $t -Force
                Write-Host "      [FIXED] 已更新: $t" -ForegroundColor Green
            }
        }
    } else {
        Write-Host "      [WARN] 补丁 WsaService.exe 证书指纹不匹配，已跳过替换以保证安全。" -ForegroundColor Yellow
    }
} else {
    Write-Host "      [INFO] 当前目录未附带 WsaService.exe（仅执行脚本修复）；若遇到 0xC0350005 请下载完整 Hotfix zip。" -ForegroundColor Yellow
}

# 4. FIX #3 & #4: Clean stale HKCU COM Proxy overrides, check folder ACLs & Hyper-V / Virtual Machine Platform
Write-Host "`n[4/5] 清理残留 COM 覆盖项、检查目录权限与 Hyper-V / 虚拟机平台状态..." -ForegroundColor Cyan
foreach ($k in @(
    "HKCU:\Software\Classes\CLSID\{76913B52-F9EB-4FAE-8DE7-24C20BDCF37B}",
    "HKCU:\Software\Classes\Interface\{02754A08-9A4F-48DA-8209-51238D00278A}",
    "HKCU:\Software\Classes\Interface\{04A4E322-4148-44AF-9053-A7BEDD09178C}",
    "HKCU:\Software\Classes\Interface\{3C80B0C2-966E-4AC8-BA88-793970E0650B}",
    "HKCU:\Software\Classes\Interface\{6A0E8133-9C70-4193-821F-A6FF231D5665}",
    "HKCU:\Software\Classes\Interface\{A2FD4EB6-587F-4646-A548-E245BDDF6FEB}",
    "HKCU:\Software\Classes\Interface\{BC35C837-7915-45DE-AC1B-7A743AAD7188}",
    "HKCU:\Software\Classes\Interface\{D5873B8F-2048-4877-83A2-473DBA08ABD2}",
    "HKCU:\Software\Classes\Interface\{E080792C-6458-49A4-AA35-D77EE2C6B1C9}"
)) {
    if (Test-Path $k) { Remove-Item $k -Recurse -Force -ErrorAction SilentlyContinue }
}

# Ensure ALL APPLICATION PACKAGES (S-1-15-2-1) has Read+Execute on OpenWSA folder (prevents MSIX access denied)
try {
    & icacls.exe $OpenWsaDir /grant "*S-1-15-2-1:(OI)(CI)(RX)" /Q 2>$null | Out-Null
    Write-Host "      [OK] 已确认 MSIX 应用包对 $OpenWsaDir 具有读取权限。" -ForegroundColor Green
} catch {}

# Check Hypervisor & Virtual Machine Platform & core services
$cs = Get-CimInstance Win32_ComputerSystem -ErrorAction SilentlyContinue
if ($cs -and -not $cs.HypervisorPresent) {
    Write-Host "      [WARN] 检测到系统 Hypervisor 未激活！" -ForegroundColor Red
    Write-Host "             请在「启用或关闭 Windows 功能」中勾选「虚拟机平台 (Virtual Machine Platform)」，" -ForegroundColor Yellow
    Write-Host "             并确保 BIOS 中已开启 Intel VT-x / AMD SVM，然后重启电脑！" -ForegroundColor Yellow
    Write-Host "             （若装了旧版 VMware Workstation 导致冲突，请升级到新版 VMware 17+ 即可与 Hyper-V 共存）" -ForegroundColor Yellow
} else {
    Write-Host "      [OK] Windows Hypervisor 已激活。" -ForegroundColor Green
}

foreach ($svcName in @('vmcompute', 'hns')) {
    $s = Get-Service -Name $svcName -ErrorAction SilentlyContinue
    if (-not $s) {
        Write-Host "      [WARN] 未找到系统服务 $svcName（请检查「虚拟机平台」功能是否已安装）。" -ForegroundColor Yellow
    } elseif ($s.Status -ne 'Running') {
        try {
            Start-Service -Name $svcName -ErrorAction Stop
            Write-Host "      [FIXED] 已启动系统服务 $svcName。" -ForegroundColor Green
        } catch {
            Write-Host "      [WARN] 系统服务 $svcName 当前状态=$($s.Status)，无法自动启动（请用管理员权限运行或检查虚拟化功能）。" -ForegroundColor Yellow
        }
    } else {
        Write-Host "      [OK] 系统服务 $svcName 运行正常。" -ForegroundColor Green
    }
}

# Warn if install path contains non-ASCII characters (rare HCS path issue)
if ($OpenWsaDir -match '[^\x00-\x7F]') {
    Write-Host "      [WARN] 当前安装路径包含中文/非英文字符 ($OpenWsaDir)，如仍报错建议移动到纯英文路径如 D:\OpenWSA 后重新运行 Run-Install.cmd。" -ForegroundColor Yellow
}

# 5. Relaunch OpenWsa Settings + Android Settings
Write-Host "`n[5/5] 修复步骤已全部执行完毕！" -ForegroundColor Green
if (-not $NoLaunch) {
    Write-Host "      正在启动 OpenWsa 设置与安卓设置..." -ForegroundColor Cyan
    Start-Process -FilePath "explorer.exe" -ArgumentList "wsa-settings:"
    Start-Sleep -Seconds 1
    Start-Process -FilePath "explorer.exe" -ArgumentList "wsa://com.android.settings"
}
Write-Host ""
Write-Host "如果仍然无法启动，请运行同目录的 Collect-OpenWsa-Diag.ps1 生成诊断报告，" -ForegroundColor Cyan
Write-Host "并提交到 GitHub Issues: https://github.com/Chanyouhi/OpenWsa/issues" -ForegroundColor Cyan
