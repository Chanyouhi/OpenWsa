$ErrorActionPreference = 'Stop'

# Auto-detect MSBuild via vswhere (supports Community / Professional / Enterprise / BuildTools)
$msbuild = $null
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (Test-Path $vswhere) {
    $msbuild = & $vswhere -latest -products * -requires Microsoft.Component.MSBuild -find 'MSBuild\**\Bin\MSBuild.exe' | Select-Object -First 1
}
if (-not $msbuild -or -not (Test-Path $msbuild)) {
    $candidates = @(
        'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\MSBuild\Current\Bin\MSBuild.exe',
        'C:\Program Files\Microsoft Visual Studio\2022\Community\MSBuild\Current\Bin\MSBuild.exe',
        'C:\Program Files\Microsoft Visual Studio\2022\Professional\MSBuild\Current\Bin\MSBuild.exe',
        'C:\Program Files\Microsoft Visual Studio\2022\Enterprise\MSBuild\Current\Bin\MSBuild.exe'
    )
    $msbuild = $candidates | Where-Object { Test-Path $_ } | Select-Object -First 1
}
if (-not $msbuild) {
    throw "MSBuild.exe (Visual Studio 2022) not found. Please install VS 2022 with Desktop Development with C++ & Windows 11 SDK."
}

Write-Host "Using MSBuild: $msbuild" -ForegroundColor Cyan

$projects = @(
    'src\App\OpenWsaSettings.vcxproj',
    'src\Service\OpenWsaService.vcxproj',
    'src\DeviceHost\OpenWsaDeviceHost.vcxproj',
    'src\Client\OpenWsaClient.vcxproj',
    'src\MediaProxy\OpenWsaMediaProxy.vcxproj',
    'src\Recovery\OpenWsaRecovery.vcxproj'
)

foreach ($rel in $projects) {
    $full = Join-Path $PSScriptRoot $rel
    if (-not (Test-Path $full)) { throw "Project not found: $full" }
    Write-Host "`n=== Building $rel (Release|x64) ===" -ForegroundColor Green
    & $msbuild $full /restore /p:Configuration=Release /p:Platform=x64 /m:2 /p:CL_MPCount=2 /v:m
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}

Write-Host "`n=== All OpenWsa host binaries built successfully! ===" -ForegroundColor Green
Write-Host "  - src\App\bin\x64\Release\OpenWsaSettings.exe"
Write-Host "  - src\Service\bin\x64\Release\OpenWsaService.exe"
Write-Host "  - src\DeviceHost\bin\x64\Release\OpenWsaDeviceHost.exe"
Write-Host "  - src\Client\bin\x64\Release\OpenWsaClient.exe"
Write-Host "  - src\MediaProxy\bin\x64\Release\OpenWsaMediaProxy.exe"
Write-Host "  - src\Recovery\bin\x64\Release\OpenWsaRecovery.exe"
Write-Host "`nTip: To also build WsaProxy.dll (COM Proxy/Stub), run: .\src\Proxy\build_proxy.ps1" -ForegroundColor Yellow
