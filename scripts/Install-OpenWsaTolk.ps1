<#
.SYNOPSIS
    Installs the Tolk speech library next to WsaClient.exe so the Android TTS bridge can speak.

.DESCRIPTION
    WsaClient's SystemUI bridge loads Tolk lazily, only when Android really asks its TTS engine
    to speak (org.openwsa.tts -> "TTS_SAY" -> Tolk). Tolk then talks through whatever screen
    reader is running (NVDA / JAWS / SuperNova / Chinese readers via byctrl / ZDSR) and falls
    back to SAPI when none is active.

    This script copies the x64 runtime files fetched by guest/a11y/prepare_tolk.sh into
    <WsaClient.exe folder>\Tolk\, which is one of the paths ClientSysUiBridge probes
    (Tolk.dll, Tolk\Tolk.dll, tools\Tolk.dll).

.PARAMETER WsaDir
    OpenWsa install folder (the one holding Install.ps1 and the VHDXs). Auto-detected from the
    registered package or a running WsaClient when omitted.

.PARAMETER SourceDir
    Folder with the fetched Tolk x64 files. Defaults to guest\a11y\tolk\x64.

.PARAMETER Uninstall
    Removes the Tolk folder again (the speech bridge then stays silent, everything else unaffected).

.EXAMPLE
    .\scripts\Install-OpenWsaTolk.ps1 -WsaDir 'D:\OpenWSA'
#>
[CmdletBinding()]
param(
    [string]$WsaDir = '',
    [string]$SourceDir = '',
    [switch]$Uninstall
)

$ErrorActionPreference = 'Stop'
$scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$repoRoot = Split-Path -Parent $scriptDir
if (-not $SourceDir) {
    $SourceDir = Join-Path $repoRoot 'guest\a11y\tolk\x64'
}

function Resolve-ClientDir {
    param([string]$ExplicitWsaDir)

    $candidates = @()
    if ($ExplicitWsaDir) {
        $candidates += $ExplicitWsaDir
        $candidates += (Join-Path $ExplicitWsaDir 'WsaClient')
    }
    if (Get-Command -Name Get-AppxPackage -ErrorAction SilentlyContinue) {
        try {
            $pkg = Get-AppxPackage -Name 'OpenWsa.AndroidSubsystem' -ErrorAction Stop
            if ($pkg -and $pkg.InstallLocation) {
                $candidates += $pkg.InstallLocation
                $candidates += (Join-Path $pkg.InstallLocation 'WsaClient')
            }
        } catch {
            # Not a Windows host or the package is not registered: fall through to other probes.
        }
    }
    try {
        $proc = Get-Process -Name WsaClient -ErrorAction Stop | Select-Object -First 1
        if ($proc -and $proc.Path) {
            $candidates += (Split-Path -Parent $proc.Path)
        }
    } catch {
        # Not running: that is fine, -WsaDir or the package probe may still find it.
    }
    foreach ($candidate in $candidates) {
        if (-not $candidate) { continue }
        if (Test-Path -LiteralPath (Join-Path $candidate 'WsaClient.exe')) {
            return (Resolve-Path -LiteralPath $candidate).Path
        }
    }
    return ''
}

Write-Output '== OpenWsa Tolk installer =='

$clientDir = Resolve-ClientDir -ExplicitWsaDir $WsaDir
if (-not $clientDir) {
    throw 'WsaClient.exe not found. Pass -WsaDir <OpenWsa install folder> (e.g. D:\OpenWSA).'
}
$tolkDir = Join-Path $clientDir 'Tolk'
Write-Output "client : $clientDir"
Write-Output "target : $tolkDir"

if ($Uninstall) {
    if (Test-Path -LiteralPath $tolkDir) {
        Remove-Item -LiteralPath $tolkDir -Recurse -Force
        Write-Output 'Removed. The Android speech bridge stays silent until Tolk is installed again.'
    } else {
        Write-Output 'Nothing to remove.'
    }
    return
}

if (-not (Test-Path -LiteralPath (Join-Path $SourceDir 'Tolk.dll'))) {
    throw "Missing $SourceDir\Tolk.dll - run guest/a11y/prepare_tolk.sh first (WSL/Linux/Git Bash)."
}

$files = Get-ChildItem -LiteralPath $SourceDir -File | Where-Object {
    $_.Extension -in @('.dll', '.conf', '.ini')
}
if ($files.Count -eq 0) {
    throw "No Tolk runtime files in $SourceDir."
}

New-Item -ItemType Directory -Path $tolkDir -Force | Out-Null
$totalBytes = 0
foreach ($file in $files) {
    Copy-Item -LiteralPath $file.FullName -Destination (Join-Path $tolkDir $file.Name) -Force
    $totalBytes += $file.Length
}
Write-Output ("  copied {0} files ({1:N0} bytes)" -f $files.Count, $totalBytes)

$dll = Join-Path $tolkDir 'Tolk.dll'
if (-not (Test-Path -LiteralPath $dll)) {
    throw "Copy finished but $dll is missing."
}
Write-Output '  note: Tolk.dll must be x64 to match WsaClient.exe; this folder came from the release''s x64\Release.'
Write-Output ''
Write-Output 'Done. Start (or restart) OpenWsa with its screen reader running, then:'
Write-Output '  * open any Android app and move with Tab / arrow keys'
Write-Output '  * WsaClient log should show: Tolk loaded from ... / Tolk speaks through ... / TTS_SAY chars=...'
Write-Output '  * toggle the Android screen reader with Win + Ctrl + T'
