# Builds 100% open-source OpenWsaProxy.dll (COM MIDL Proxy/Stub) replacing Microsoft WsaProxy.dll.
$ErrorActionPreference = 'Stop'

$proxyDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$outDir = Join-Path $proxyDir 'bin\x64\Release'
$genDir = Join-Path $proxyDir 'obj\x64\Release'
New-Item -ItemType Directory -Force -Path $outDir, $genDir | Out-Null

$vcvars = 'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat'
if (-not (Test-Path $vcvars)) {
    throw "vcvars64.bat not found at $vcvars"
}

$cmd = @"
call "$vcvars" >nul
midl /nologo /env x64 /Oicf /protocol dce /robust /out "$genDir" /h OpenWsaProxy.h /iid OpenWsaProxy_i.c /proxy OpenWsaProxy_p.c /dlldata dlldata.c "$proxyDir\OpenWsaProxy.idl"
if errorlevel 1 exit /b 1
cl /nologo /O2 /MT /W3 /DWIN32 /D_WIN64 /DREGISTER_PROXY_DLL /D_WIN32_WINNT=0x0A00 /D"PROXY_CLSID_IS={0x76913B52,0xF9EB,0x4FAE,{0x8D,0xE7,0x24,0xC2,0x0B,0xDC,0xF3,0x7B}}" /I"$genDir" /Fo"$genDir\\" "$genDir\dlldata.c" "$genDir\OpenWsaProxy_p.c" "$genDir\OpenWsaProxy_i.c" /link /DLL /DEF:"$proxyDir\OpenWsaProxy.def" /OUT:"$outDir\OpenWsaProxy.dll" rpcrt4.lib ole32.lib oleaut32.lib uuid.lib
if errorlevel 1 exit /b 1
"@

$batPath = Join-Path $genDir 'build_proxy.cmd'
Set-Content -Path $batPath -Value $cmd -Encoding ASCII
& cmd.exe /c $batPath
if ($LASTEXITCODE -ne 0) {
    throw "OpenWsaProxy build failed (exit=$LASTEXITCODE)"
}

$dll = Join-Path $outDir 'OpenWsaProxy.dll'
Write-Host ("BUILT: $dll (" + (Get-Item $dll).Length + " bytes)")
