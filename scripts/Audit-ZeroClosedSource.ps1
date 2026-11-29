<#
.SYNOPSIS
    Audits D:\WSABuilds\WSA to prove ZERO closed-source Microsoft WSA/WSL binaries remain.
.DESCRIPTION
    Scans every .exe, .dll, .winmd, .img, .bak*, and .disabled file under -WsaDir.
    Flags:
      1. Any known closed-source Microsoft WSA/WSL filename or stale backup.
      2. Any PE binary signed by Microsoft whose FileVersionInfo indicates WSA or WSL.
      3. Any legacy Microsoft initrd.img or Microsoft-signed WsaProxy.dll / WsaClient.exe / WsaService.exe.
    Exits 0 ONLY when ClosedSourceViolations == 0.
#>
[CmdletBinding()]
param(
    [string]$WsaDir = 'D:\WSABuilds\WSA'
)

$ErrorActionPreference = 'Stop'

if (-not (Test-Path -LiteralPath $WsaDir)) {
    Write-Error "WsaDir not found: $WsaDir"
    exit 2
}

$forbiddenNames = @(
    'wslcore.dll',
    'wsldevicehost.dll',
    'wslrelay.exe',
    'lxutil.dll',
    'WSACodecs.dll',
    'vulkan_dzn.dll',
    'WsaSettingsBroker.exe',
    'WSACrashUploader.exe',
    'WSACrashHelper.dll',
    'WsaSetup.exe',
    'WsaSettings.exe',
    'WsaSettings.winmd',
    'initrd.img',
    'Dia2Lib.dll',
    'TraceReloggerLib.dll'
)

$openWsaOwnedRelPaths = @(
    'WsaClient\WsaClient.exe',
    'WsaService\WsaService.exe',
    'WsaProxy\WsaProxy.dll',
    'OpenWsaSettings\OpenWsaSettings.exe',
    'OpenWsaSettings\OpenWsaSettings.winmd',
    'OpenWsaRecovery.exe',
    'gfxstream_backend.dll',
    'Tools\openwsa-initrd.img',
    'Tools\WsaIconSync.exe'
)

$violations = New-Object System.Collections.Generic.List[object]
$openWsaFiles = New-Object System.Collections.Generic.List[object]
$publicSdkFiles = New-Object System.Collections.Generic.List[object]

$allFiles = Get-ChildItem -LiteralPath $WsaDir -Recurse -File | Where-Object {
    $_.Name -match '\.(exe|dll|winmd|img|disabled)$' -or
    $_.Name -match '\.bak' -or
    $_.Name -match '^initrd\.img'
}

foreach ($f in $allFiles) {
    $rel = $f.FullName.Substring($WsaDir.Length).TrimStart('\')
    $name = $f.Name

    # 1. Forbidden exact closed-source WSA/WSL filenames
    if ($forbiddenNames -contains $name) {
        $violations.Add([pscustomobject]@{ Path = $rel; Size = $f.Length; Reason = 'Forbidden closed-source MS WSA/WSL binary' })
        continue
    }

    # 2. Forbidden legacy initrd backups or MS .bak_orig / .disabled leftovers
    if ($name -match '^initrd\.img' -or $name -match '\.bak_orig$' -or $name -match '^WsaInjector\.exe') {
        $violations.Add([pscustomobject]@{ Path = $rel; Size = $f.Length; Reason = 'Legacy closed-source MS WSA backup/initrd leftover' })
        continue
    }

    # 3. Root-level stale WsaClient.exe (active OpenWsa client lives in WsaClient\WsaClient.exe)
    if ($rel -ieq 'WsaClient.exe') {
        $violations.Add([pscustomobject]@{ Path = $rel; Size = $f.Length; Reason = 'Stale root MS WsaClient.exe stub' })
        continue
    }

    # 4. Inspect PE signature + version metadata for .exe/.dll
    $isPe = $f.Extension -in @('.exe', '.dll')
    $signer = ''
    $product = ''
    $desc = ''
    if ($isPe) {
        try {
            $sig = Get-AuthenticodeSignature -LiteralPath $f.FullName -ErrorAction SilentlyContinue
            if ($sig -and $sig.SignerCertificate) {
                $signer = $sig.SignerCertificate.Subject
            }
        } catch {}
        try {
            $vi = $f.VersionInfo
            $product = [string]$vi.ProductName
            $desc = [string]$vi.FileDescription
        } catch {}
    }

    $isMsSigned = $signer -match 'CN=Microsoft'
    $isWsaOrWslMeta = ($product -match 'Windows Subsystem for (Android|Linux)') -or
                      ($desc -match 'Windows Subsystem for (Android|Linux)|WsaProxy|WsaService|WsaClient|WsaSettings|WsaSetup|WslDeviceHost')

    if ($isMsSigned -and $isWsaOrWslMeta) {
        $violations.Add([pscustomobject]@{ Path = $rel; Size = $f.Length; Reason = "Microsoft-signed WSA/WSL binary ($product / $desc)" })
        continue
    }

    # Verify our owned OpenWSA binaries are NOT Microsoft-signed originals
    if ($openWsaOwnedRelPaths -contains $rel) {
        if ($isMsSigned) {
            $violations.Add([pscustomobject]@{ Path = $rel; Size = $f.Length; Reason = 'Expected self-built OpenWSA binary, found Microsoft-signed PE!' })
        } else {
            $openWsaFiles.Add([pscustomobject]@{ Path = $rel; Size = $f.Length; Source = 'OpenWSA Self-Built (Open Source)' })
        }
        continue
    }

    # Categorize remaining public/SDK/open-source runtimes
    $category = 'Public / OS / SDK Runtime'
    if ($rel -match '^OpenWsaSettings\\') { $category = 'Windows App SDK / WinUI 3 Redistributable' }
    elseif ($rel -match '^Tools\\platform-tools\\') { $category = 'Google Android Platform-Tools (ADB)' }
    elseif ($name -in @('libEGL.dll', 'libGLESv2.dll')) { $category = 'Google ANGLE (BSD Open Source)' }
    elseif ($name -eq 'vulkan-1.dll') { $category = 'Khronos Vulkan Loader (Apache-2.0)' }
    elseif ($name -eq 'dxil.dll') { $category = 'DirectX Shader Compiler (Open Source)' }
    elseif ($name -match '^Microsoft\.Web\.WebView2') { $category = 'Microsoft Edge WebView2 SDK Runtime' }

    $publicSdkFiles.Add([pscustomobject]@{ Path = $rel; Size = $f.Length; Category = $category })
}

# 5. Mandatory presence check for our open-source core artifacts
$requiredOpenSource = @(
    'WsaClient\WsaClient.exe',
    'WsaService\WsaService.exe',
    'WsaProxy\WsaProxy.dll',
    'OpenWsaSettings\OpenWsaSettings.exe',
    'OpenWsaRecovery.exe',
    'gfxstream_backend.dll',
    'Tools\openwsa-initrd.img'
)
foreach ($req in $requiredOpenSource) {
    $full = Join-Path $WsaDir $req
    if (-not (Test-Path -LiteralPath $full)) {
        $violations.Add([pscustomobject]@{ Path = $req; Size = 0; Reason = 'MISSING required OpenWSA open-source artifact!' })
    }
}

Write-Output '============================================================'
Write-Output " OpenWSA Zero-Closed-Source Audit: $WsaDir"
Write-Output '============================================================'
Write-Output ''
Write-Output ("OpenWSA Self-Built Open-Source Artifacts ({0}):" -f $openWsaFiles.Count)
$openWsaFiles | Sort-Object Path | Format-Table -AutoSize
Write-Output ("Public / Open-Source / SDK Runtimes ({0} files; summary by category):" -f $publicSdkFiles.Count)
$publicSdkFiles | Group-Object Category | Select-Object Name,Count | Format-Table -AutoSize
Write-Output ''
Write-Output ("CLOSED_SOURCE_WSA_FILES={0}" -f $violations.Count)
if ($violations.Count -gt 0) {
    Write-Output 'VIOLATIONS DETECTED:'
    $violations | Format-Table -AutoSize
    exit 1
}

Write-Output 'AUDIT_RESULT=PASS (0 closed-source Microsoft WSA/WSL binaries remain)'
exit 0
