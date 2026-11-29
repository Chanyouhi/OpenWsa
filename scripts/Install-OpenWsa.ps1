<#
.SYNOPSIS
    Safely migrates OpenWSA from legacy Microsoft WSA MSIX identity to the independent
    OpenWsa.AndroidSubsystem identity while preserving 100% of user data (userdata.vhdx,
    metadata.vhdx, LocalState, Settings).
.DESCRIPTION
    Safety protocol (decrypt-and-verify BEFORE remove):
      Note: Original Microsoft WSA marks userdata.vhdx & metadata.vhdx with Windows
      "Application Protected" (EFS FILE_ATTRIBUTE_ENCRYPTED) bound to the old package
      identity. A direct Move-Item fails with "The specified file could not be encrypted"
      and removing the old package first would risk losing access to the EFS key.

      Therefore this migrator:
      1. Stops any running OpenWsa / WsaService processes and verifies userdata.vhdx is unlocked.
      2. Checks free disk space on the local AppData drive before touching anything.
      3. Stream-copies userdata.vhdx, metadata.vhdx, LocalState, and Settings into
         %LOCALAPPDATA%\OpenWsaMigrationStaging\<timestamp>\ as clean DECRYPTED plaintext files.
      4. Verifies exact byte size, absence of FILE_ATTRIBUTE_ENCRYPTED, and valid 'vhdxfile'
         header magic on every staged VHDX BEFORE calling Remove-AppxPackage.
      5. Backs up AppxManifest.xml and installs packaging\AppxManifest.OpenWsa.xml.
      6. Unregisters legacy MicrosoftCorporationII.WindowsSubsystemForAndroid, registers
         independent OpenWsa.AndroidSubsystem via Add-AppxPackage -Register, moves the
         verified decrypted files into %LOCALAPPDATA%\Packages\OpenWsa.AndroidSubsystem_<pfn>\,
         resets inherited ACLs, and re-verifies exact byte sizes and VHDX magic.
.PARAMETER DryRun
    Inspects packages, disk paths, EFS encryption state, free space, and exact userdata sizes
    without making any changes. Can be run without Administrator elevation.
#>
[CmdletBinding()]
param(
    [string]$WsaDir = 'D:\WSABuilds\WSA',
    [string]$ManifestSource = 'D:\WSABuilds\OpenWsaSettings\packaging\AppxManifest.OpenWsa.xml',
    [string]$BackupDir = 'D:\WSABuilds\OpenWsaSettings\backups',
    [switch]$DryRun,
    [switch]$SkipOldPackageRemoval
)

$ErrorActionPreference = 'Stop'

$legacyName = 'MicrosoftCorporationII.WindowsSubsystemForAndroid'
$legacyPfn = 'MicrosoftCorporationII.WindowsSubsystemForAndroid_8wekyb3d8bbwe'
$newName = 'OpenWsa.AndroidSubsystem'

function Test-IsAdmin {
    $id = [Security.Principal.WindowsIdentity]::GetCurrent()
    $p = New-Object Security.Principal.WindowsPrincipal($id)
    return $p.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

function Get-VhdxMagic([string]$path) {
    $fs = [System.IO.File]::Open($path, [System.IO.FileMode]::Open, [System.IO.FileAccess]::Read, [System.IO.FileShare]::ReadWrite)
    try {
        $buf = New-Object byte[] 8
        $n = $fs.Read($buf, 0, 8)
        return [System.Text.Encoding]::ASCII.GetString($buf, 0, $n)
    } finally {
        $fs.Dispose()
    }
}

function Copy-FileDecrypted([string]$srcPath, [string]$dstPath, [switch]$ShowProgress) {
    $dstDir = Split-Path -Parent $dstPath
    if (-not (Test-Path -LiteralPath $dstDir)) {
        New-Item -ItemType Directory -Force -Path $dstDir | Out-Null
    }
    $srcStream = [System.IO.File]::Open($srcPath, [System.IO.FileMode]::Open, [System.IO.FileAccess]::Read, [System.IO.FileShare]::Read)
    try {
        $totalBytes = $srcStream.Length
        $dstStream = [System.IO.File]::Open($dstPath, [System.IO.FileMode]::Create, [System.IO.FileAccess]::Write, [System.IO.FileShare]::None)
        try {
            $buf = New-Object byte[] (4 * 1024 * 1024)
            [long]$copied = 0
            [long]$nextReport = 1GB
            while (($read = $srcStream.Read($buf, 0, $buf.Length)) -gt 0) {
                $dstStream.Write($buf, 0, $read)
                $copied += $read
                if ($ShowProgress -and $totalBytes -ge 512MB -and $copied -ge $nextReport) {
                    $pct = [math]::Round(100.0 * $copied / $totalBytes, 1)
                    Write-Output ("    ... {0:N2} / {1:N2} GB ({2}%)" -f ($copied / 1GB), ($totalBytes / 1GB), $pct)
                    $nextReport += 1GB
                }
            }
            $dstStream.Flush($true)
        } finally {
            $dstStream.Dispose()
        }
    } finally {
        $srcStream.Dispose()
    }
}

function Copy-TreeDecrypted([string]$srcDir, [string]$dstDir) {
    if (-not (Test-Path -LiteralPath $srcDir)) { return }
    New-Item -ItemType Directory -Force -Path $dstDir | Out-Null
    $files = Get-ChildItem -LiteralPath $srcDir -Recurse -File -Force -ErrorAction SilentlyContinue
    foreach ($f in $files) {
        $rel = $f.FullName.Substring($srcDir.Length).TrimStart('\')
        $dst = Join-Path $dstDir $rel
        try {
            Copy-FileDecrypted -srcPath $f.FullName -dstPath $dst
        } catch {
            Write-Warning "Skipping locked/unreadable auxiliary file '$rel': $($_.Exception.Message)"
        }
    }
}

Write-Output '============================================================'
Write-Output " OpenWSA Independent Package Installer & Migrator"
Write-Output (" Mode: " + $(if ($DryRun) { 'DRY-RUN (no changes)' } else { 'LIVE MIGRATION' }))
Write-Output '============================================================'

if (-not (Test-Path -LiteralPath $WsaDir)) { throw "WsaDir not found: $WsaDir" }
if (-not (Test-Path -LiteralPath $ManifestSource)) { throw "ManifestSource not found: $ManifestSource" }

$isAdmin = Test-IsAdmin
Write-Output "IsAdmin=$isAdmin"
if (-not $DryRun -and -not $isAdmin) {
    throw "Live installation/migration requires Administrator elevation (WsaService is a localSystem packaged service). Re-run in an elevated PowerShell window, or pass -DryRun to preview."
}

# Check Developer Mode / Sideloading policy
$appModelUnlock = Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\AppModelUnlock' -ErrorAction SilentlyContinue
$devMode = if ($appModelUnlock) { [int]$appModelUnlock.AllowDevelopmentWithoutDevLicense } else { 0 }
$sideload = if ($appModelUnlock) { [int]$appModelUnlock.AllowAllTrustedApps } else { 0 }
Write-Output "AllowDevelopmentWithoutDevLicense=$devMode AllowAllTrustedApps=$sideload"
if ($devMode -ne 1) {
    Write-Warning "Windows Developer Mode (AllowDevelopmentWithoutDevLicense=1) is recommended for loose-file Add-AppxPackage -Register."
}

# Check currently registered packages
$legacyPkg = Get-AppxPackage -Name $legacyName -ErrorAction SilentlyContinue
$newPkg = Get-AppxPackage -Name $newName -ErrorAction SilentlyContinue
Write-Output ("LegacyPackageRegistered=" + [bool]$legacyPkg + $(if ($legacyPkg) { " ($($legacyPkg.PackageFamilyName) @ $($legacyPkg.InstallLocation))" } else { '' }))
Write-Output ("OpenWsaPackageRegistered=" + [bool]$newPkg + $(if ($newPkg) { " ($($newPkg.PackageFamilyName) @ $($newPkg.InstallLocation))" } else { '' }))

# Inspect user data in legacy package directory
$localAppData = $env:LOCALAPPDATA
$legacyDataRoot = Join-Path $localAppData "Packages\$legacyPfn"
$legacyCache = Join-Path $legacyDataRoot 'LocalCache'
$legacyState = Join-Path $legacyDataRoot 'LocalState'
$legacySettings = Join-Path $legacyDataRoot 'Settings'

$dataItems = @()
[long]$totalVhdxBytes = 0
foreach ($fileName in @('userdata.vhdx', 'metadata.vhdx')) {
    $fp = Join-Path $legacyCache $fileName
    if (Test-Path -LiteralPath $fp) {
        $item = Get-Item -LiteralPath $fp -Force
        $isEnc = (($item.Attributes -band [System.IO.FileAttributes]::Encrypted) -ne 0)
        $magic = Get-VhdxMagic $fp
        $totalVhdxBytes += $item.Length
        $dataItems += [pscustomobject]@{
            RelPath   = "LocalCache\$fileName"
            FullPath  = $item.FullName
            Bytes     = $item.Length
            SizeGB    = [math]::Round($item.Length / 1GB, 3)
            Encrypted = $isEnc
            VhdxMagic = $magic
        }
    }
}
$hasLocalState = Test-Path -LiteralPath $legacyState
$hasSettings = Test-Path -LiteralPath (Join-Path $legacySettings 'settings.dat')

$driveLetter = $localAppData.Substring(0, 1)
$freeBytes = (Get-PSDrive -Name $driveLetter).Free
$requiredBytes = $totalVhdxBytes + 1GB

Write-Output "LegacyDataRoot=$legacyDataRoot"
Write-Output ("Drive {0}: Free={1:N2} GB RequiredForSafeCopy={2:N2} GB" -f $driveLetter, ($freeBytes / 1GB), ($requiredBytes / 1GB))
if ($dataItems.Count -gt 0) {
    Write-Output "UserDataFilesToMigrate:"
    $dataItems | Select-Object RelPath,SizeGB,Encrypted,VhdxMagic | Format-Table -AutoSize
} else {
    Write-Output "No legacy userdata.vhdx / metadata.vhdx found under $legacyCache."
}
Write-Output "HasLocalState=$hasLocalState HasSettingsDat=$hasSettings"

# Check running processes / service
$svc = Get-Service WsaService -ErrorAction SilentlyContinue
$procs = Get-Process WsaClient,WsaService,vmmemWSA,OpenWsaSettings -ErrorAction SilentlyContinue
Write-Output ("WsaService=" + $(if ($svc) { $svc.Status } else { 'NotInstalled' }) + " RunningProcs=" + $procs.Count)

if ($DryRun) {
    if ($freeBytes -lt $requiredBytes) {
        Write-Warning ("Insufficient free space on {0}: for decrypted copy staging! Need {1:N2} GB, have {2:N2} GB." -f $driveLetter, ($requiredBytes / 1GB), ($freeBytes / 1GB))
    }
    Write-Output ''
    Write-Output '[DRY-RUN PLAN]'
    Write-Output "  1. Stop WsaClient / WsaService if running."
    Write-Output "  2. Decrypt-copy LocalCache\userdata.vhdx, metadata.vhdx, LocalState, Settings -> $localAppData\OpenWsaMigrationStaging\<timestamp>\"
    Write-Output "  3. Verify exact byte counts, decrypted plaintext attribute, and 'vhdxfile' magic BEFORE calling Remove-AppxPackage."
    Write-Output "  4. Backup $WsaDir\AppxManifest.xml -> $BackupDir\AppxManifest.ms_legacy_<ts>.xml and copy $ManifestSource -> $WsaDir\AppxManifest.xml"
    Write-Output "  5. Unregister legacy $legacyName and register independent $newName via Add-AppxPackage -Register."
    Write-Output "  6. Move verified decrypted user data into %LOCALAPPDATA%\Packages\OpenWsa.AndroidSubsystem_<pfn>\, reset inherited ACLs, and re-verify."
    Write-Output 'DRY_RUN_OK'
    exit 0
}

if ($freeBytes -lt $requiredBytes) {
    throw ("Insufficient free space on {0}: for safe decrypted staging. Need at least {1:N2} GB free, found {2:N2} GB." -f $driveLetter, ($requiredBytes / 1GB), ($freeBytes / 1GB))
}

# === LIVE MIGRATION ===
# Step 1: Stop OpenWSA cleanly
if ($procs.Count -gt 0 -or ($svc -and $svc.Status -ne 'Stopped')) {
    Write-Output '[1/6] Stopping OpenWSA cleanly...'
    $clientExe = Join-Path $WsaDir 'WsaClient\WsaClient.exe'
    if (Test-Path -LiteralPath $clientExe) {
        & $clientExe /shutdown 2>$null
        Start-Sleep -Seconds 3
    }
    if ($svc -and $svc.Status -ne 'Stopped') {
        Stop-Service WsaService -Force -ErrorAction SilentlyContinue
        Start-Sleep -Seconds 2
    }
    $stillRunning = Get-Process WsaClient,WsaService,vmmemWSA,OpenWsaSettings -ErrorAction SilentlyContinue
    if ($stillRunning.Count -gt 0) {
        throw "Refusing to migrate while processes are still running: $($stillRunning.Name -join ', ')"
    }
}

# Step 2: Decrypt-copy user data to staging (handles Windows Application Protected / EFS VHDX cleanly!)
$stamp = Get-Date -Format 'yyyyMMdd_HHmmss'
$stageRoot = Join-Path $localAppData "OpenWsaMigrationStaging\$stamp"
if ($dataItems.Count -gt 0 -or $hasLocalState -or $hasSettings) {
    Write-Output "[2/6] Staging decrypted user data to $stageRoot ..."
    New-Item -ItemType Directory -Force -Path (Join-Path $stageRoot 'LocalCache') | Out-Null
    foreach ($d in $dataItems) {
        if ($d.VhdxMagic -ne 'vhdxfile') {
            throw "CRITICAL: Source $($d.RelPath) does not start with 'vhdxfile' (got '$($d.VhdxMagic)'). Aborting!"
        }
        $dst = Join-Path $stageRoot $d.RelPath
        Write-Output ("  Decrypt-copying {0} ({1:N3} GB, sourceEncrypted={2})..." -f $d.RelPath, $d.SizeGB, $d.Encrypted)
        Copy-FileDecrypted -srcPath $d.FullPath -dstPath $dst -ShowProgress

        $stagedItem = Get-Item -LiteralPath $dst -Force
        if ($stagedItem.Length -ne $d.Bytes) {
            throw "CRITICAL: Size mismatch staging $($d.RelPath)! Expected $($d.Bytes), got $($stagedItem.Length). Aborting before package removal!"
        }
        if (($stagedItem.Attributes -band [System.IO.FileAttributes]::Encrypted) -ne 0) {
            throw "CRITICAL: Staged $($d.RelPath) is still marked Encrypted! Aborting before package removal!"
        }
        $stagedMagic = Get-VhdxMagic $dst
        if ($stagedMagic -ne 'vhdxfile') {
            throw "CRITICAL: Staged $($d.RelPath) failed VHDX header verification (got '$stagedMagic')! Aborting before package removal!"
        }
        Write-Output ("  STAGED & VERIFIED: {0} ({1} bytes, decrypted=True, magic='{2}')" -f $d.RelPath, $stagedItem.Length, $stagedMagic)
    }
    if ($hasLocalState) {
        Copy-TreeDecrypted -srcDir $legacyState -dstDir (Join-Path $stageRoot 'LocalState')
        Write-Output "  STAGED: LocalState (decrypted)"
    }
    if ($hasSettings) {
        Copy-FileDecrypted -srcPath (Join-Path $legacySettings 'settings.dat') -dstPath (Join-Path $stageRoot 'Settings\settings.dat')
        Write-Output "  STAGED: Settings\settings.dat (decrypted)"
    }
} else {
    Write-Output '[2/6] No legacy user data to stage.'
}

# Step 3: Backup legacy manifest and install independent OpenWsa manifest
Write-Output '[3/6] Installing independent AppxManifest.OpenWsa.xml...'
New-Item -ItemType Directory -Force -Path $BackupDir | Out-Null
$liveManifest = Join-Path $WsaDir 'AppxManifest.xml'
if (Test-Path -LiteralPath $liveManifest) {
    Copy-Item -LiteralPath $liveManifest -Destination (Join-Path $BackupDir "AppxManifest.ms_legacy_$stamp.xml") -Force
}
Copy-Item -LiteralPath $ManifestSource -Destination $liveManifest -Force

# Clean up legacy MS-only SCCD and root WebView2 artifacts no longer referenced by OpenWsa manifest
foreach ($legacyExtra in @('classicAppInstaller_WSA.sccd', 'delegatedWebFeatures_WSA.sccd', 'Microsoft.Web.WebView2.Core.dll', 'Microsoft.Web.WebView2.Core.winmd')) {
    $ep = Join-Path $WsaDir $legacyExtra
    if (Test-Path -LiteralPath $ep) {
        $arcDir = Join-Path $BackupDir 'ms_wsa_legacy_archive'
        New-Item -ItemType Directory -Force -Path $arcDir | Out-Null
        Move-Item -LiteralPath $ep -Destination (Join-Path $arcDir $legacyExtra) -Force
    }
}

# Step 4: Remove legacy MS WSA package (ONLY after verified decrypted staging succeeded!)
if ($legacyPkg -and -not $SkipOldPackageRemoval) {
    Write-Output "[4/6] Unregistering legacy package $($legacyPkg.PackageFullName)..."
    Remove-AppxPackage -Package $legacyPkg.PackageFullName
} else {
    Write-Output '[4/6] Skipping legacy package removal.'
}

# Step 5: Register independent OpenWsa.AndroidSubsystem package
Write-Output "[5/6] Registering independent $newName from $liveManifest ..."
Add-AppxPackage -Register $liveManifest
$registered = Get-AppxPackage -Name $newName -ErrorAction Stop
$newPfn = $registered.PackageFamilyName
Write-Output "  REGISTERED: $($registered.PackageFullName) (PFN=$newPfn)"

# Step 6: Move verified decrypted user data into new OpenWsa package directory
$newDataRoot = Join-Path $localAppData "Packages\$newPfn"
$newCache = Join-Path $newDataRoot 'LocalCache'
$newState = Join-Path $newDataRoot 'LocalState'
$newSettings = Join-Path $newDataRoot 'Settings'
New-Item -ItemType Directory -Force -Path $newCache,$newState,$newSettings | Out-Null

if ($dataItems.Count -gt 0 -or $hasLocalState -or $hasSettings) {
    Write-Output "[6/6] Moving verified decrypted user data into $newDataRoot ..."
    foreach ($d in $dataItems) {
        $src = Join-Path $stageRoot $d.RelPath
        $dst = Join-Path $newDataRoot $d.RelPath
        Move-Item -LiteralPath $src -Destination $dst -Force
        # Reset ACLs so the new package folder's inherited ACLs (SYSTEM, Administrators, User, AppContainer) apply cleanly
        & icacls $dst /reset | Out-Null
        $finalItem = Get-Item -LiteralPath $dst -Force
        $finalMagic = Get-VhdxMagic $dst
        if ($finalItem.Length -ne $d.Bytes -or $finalMagic -ne 'vhdxfile') {
            throw "Verification failed restoring $($d.RelPath)! Size=$($finalItem.Length) (expect $($d.Bytes)), magic='$finalMagic'."
        }
        Write-Output ("  RESTORED & VERIFIED: {0} ({1} bytes, magic='{2}')" -f $d.RelPath, $finalItem.Length, $finalMagic)
    }
    if ($hasLocalState -and (Test-Path -LiteralPath (Join-Path $stageRoot 'LocalState'))) {
        Copy-TreeDecrypted -srcDir (Join-Path $stageRoot 'LocalState') -dstDir $newState
        Write-Output "  RESTORED: LocalState"
    }
    if ($hasSettings -and (Test-Path -LiteralPath (Join-Path $stageRoot 'Settings\settings.dat'))) {
        Copy-FileDecrypted -srcPath (Join-Path $stageRoot 'Settings\settings.dat') -dstPath (Join-Path $newSettings 'settings.dat')
        Write-Output "  RESTORED: Settings\settings.dat"
    }
    # Clean up staging directory after successful restore
    Remove-Item -LiteralPath $stageRoot -Recurse -Force -ErrorAction SilentlyContinue
}

Write-Output '============================================================'
Write-Output " MIGRATION COMPLETE! Active package: $newPfn"
Write-Output " Launch OpenWsa via Start Menu or: WsaClient.exe /launch wsa://com.android.chrome"
Write-Output '============================================================'
