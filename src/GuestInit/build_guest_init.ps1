$ErrorActionPreference = 'Stop'

$scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$binDir = Join-Path $scriptDir 'bin'
New-Item -ItemType Directory -Force -Path $binDir | Out-Null

$wslSrc = '/mnt/d/WSABuilds/OpenWsaSettings/src/GuestInit/openwsa_init.c'
$wslOut = '/mnt/d/WSABuilds/OpenWsaSettings/src/GuestInit/bin/openwsa-init'

Write-Host '[Stage 1B] Compiling static x86_64 openwsa-init via WSL gcc...'
& wsl -d Ubuntu-26.04 -- gcc -O2 -static -Wall -Wextra -Werror -s -o $wslOut $wslSrc
if ($LASTEXITCODE -ne 0) { throw "gcc compilation failed ($LASTEXITCODE)" }

Write-Host '[Stage 1B] Running openwsa-init --self-test...'
& wsl -d Ubuntu-26.04 -- $wslOut --self-test
if ($LASTEXITCODE -ne 0) { throw "openwsa-init --self-test failed ($LASTEXITCODE)" }

Write-Host '[Stage 1B] Terminating WSL Ubuntu-26.04 to keep host clean...'
& wsl --terminate Ubuntu-26.04

$winBin = Join-Path $binDir 'openwsa-init'
$cleanInitrd = Join-Path $binDir 'openwsa-initrd.img'
$packPy = Join-Path $scriptDir 'pack_initrd.py'

Write-Host '[Stage 1B] Packing pure open-source openwsa-initrd.img...'
& python $packPy --init-bin $winBin --output $cleanInitrd
if ($LASTEXITCODE -ne 0) { throw "pack_initrd.py (clean) failed ($LASTEXITCODE)" }

$deployTarget = 'D:\WSABuilds\WSA\Tools\openwsa-initrd.img'
if (Test-Path (Split-Path -Parent $deployTarget)) {
    Copy-Item -Force $cleanInitrd $deployTarget
    Write-Host "[Stage 1B] Deployed $deployTarget"
}

Write-Host '[Stage 1B] Build & verification PASSED.'
