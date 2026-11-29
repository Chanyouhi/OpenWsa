<#
.SYNOPSIS
    Packages one or more OpenWSA partition images (.vhdx, raw .img, Android sparse .img, or boot.img)
    into a standard openwsa-rom-v1 flashable .zip archive with SHA-256 manifest.json.
.EXAMPLE
    .\New-OpenWsaRomZip.ps1 -OutZip .\MyRom.zip -Version "1.0.0" -System .\system.img -Boot .\boot.img
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory=$true)][string]$OutZip,
    [string]$Name = "OpenWSA Custom ROM",
    [string]$Version = "1.0.0",
    [int]$AndroidApi = 35,
    [switch]$WipeData,
    [string]$Boot,
    [string]$System,
    [string]$Product,
    [string]$SystemExt,
    [string]$Vendor
)

$ErrorActionPreference = 'Stop'

$map = [ordered]@{}
if ($Boot)      { $map['boot']       = (Resolve-Path $Boot).Path }
if ($System)    { $map['system']     = (Resolve-Path $System).Path }
if ($Product)   { $map['product']    = (Resolve-Path $Product).Path }
if ($SystemExt) { $map['system_ext'] = (Resolve-Path $SystemExt).Path }
if ($Vendor)    { $map['vendor']     = (Resolve-Path $Vendor).Path }

if ($map.Count -eq 0) {
    throw "Please specify at least one partition (-Boot, -System, -Product, -SystemExt, -Vendor)."
}

$stage = Join-Path $env:TEMP ("OpenWsaRomPack_" + [Guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Path $stage -Force | Out-Null

try {
    $partsObj = [ordered]@{}
    foreach ($kv in $map.GetEnumerator()) {
        $part = $kv.Key
        $src = $kv.Value
        $ext = [System.IO.Path]::GetExtension($src).ToLowerInvariant()
        if ([string]::IsNullOrEmpty($ext)) { $ext = ".img" }
        $dstName = "$part$ext"
        $dstPath = Join-Path $stage $dstName
        Write-Host "Staging $part ($dstName)..."
        Copy-Item -LiteralPath $src -Destination $dstPath -Force
        $sha = (Get-FileHash -LiteralPath $dstPath -Algorithm SHA256).Hash.ToUpperInvariant()
        $len = (Get-Item -LiteralPath $dstPath).Length
        $partsObj[$part] = [ordered]@{
            file   = $dstName
            size   = $len
            sha256 = $sha
        }
        Write-Host ("  SHA-256: {0} ({1:N1} MB)" -f $sha, ($len / 1MB))
    }

    $manifest = [ordered]@{
        schema      = "openwsa-rom-v1"
        name        = $Name
        version     = $Version
        android_api = $AndroidApi
        created_utc = [DateTime]::UtcNow.ToString("o")
        wipe_data   = [bool]$WipeData
        partitions  = $partsObj
    }

    $manifestPath = Join-Path $stage "manifest.json"
    ($manifest | ConvertTo-Json -Depth 6) | Set-Content -LiteralPath $manifestPath -Encoding UTF8

    $outFull = [System.IO.Path]::GetFullPath($OutZip)
    $outDir = Split-Path -Parent $outFull
    if ($outDir -and -not (Test-Path $outDir)) {
        New-Item -ItemType Directory -Path $outDir -Force | Out-Null
    }
    if (Test-Path $outFull) { Remove-Item -LiteralPath $outFull -Force }

    Write-Host "Creating ROM package $outFull..."
    & C:\Windows\System32\tar.exe -a -cf $outFull -C $stage .
    if ($LASTEXITCODE -ne 0) { throw "tar.exe failed with exit code $LASTEXITCODE" }

    $finalSha = (Get-FileHash -LiteralPath $outFull -Algorithm SHA256).Hash.ToUpperInvariant()
    $finalLen = (Get-Item -LiteralPath $outFull).Length
    Write-Host ("DONE: {0} ({1:N1} MB) SHA-256={2}" -f $outFull, ($finalLen / 1MB), $finalSha) -ForegroundColor Green
} finally {
    Remove-Item -LiteralPath $stage -Recurse -Force -ErrorAction SilentlyContinue
}
