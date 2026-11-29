$ErrorActionPreference = 'Stop'

$root = Split-Path $PSScriptRoot -Parent
$bin = Join-Path $root 'src\App\bin\x64\Release'
$wsaDir = 'D:\WSABuilds\WSA'
$targetAppDir = Join-Path $wsaDir 'OpenWsaSettings'
$origPriBak = Join-Path $wsaDir 'resources.pri.bak_orig'
$manifestPath = Join-Path $wsaDir 'AppxManifest.xml'
$manifestBak = Join-Path $wsaDir 'AppxManifest.xml.bak_orig'
$makepri = 'C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x64\makepri.exe'

if (-not (Test-Path (Join-Path $bin 'OpenWsaSettings.exe'))) {
    throw "Build output not found: $bin\OpenWsaSettings.exe. Run build.ps1 first."
}
if (-not (Test-Path $origPriBak)) {
    throw "Original WSA PRI backup not found: $origPriBak"
}
if (-not (Test-Path $manifestPath)) {
    throw "WSA AppxManifest.xml not found: $manifestPath"
}
if (-not (Test-Path $makepri)) {
    throw "makepri.exe not found: $makepri"
}

# 1. Stop running settings / WSA UI processes before swapping files
Get-Process OpenWsaSettings, WsaSettings -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
$wsaAlias = Join-Path $env:LOCALAPPDATA 'Microsoft\WindowsApps\MicrosoftCorporationII.WindowsSubsystemForAndroid_8wekyb3d8bbwe\WsaClient.exe'
if ((Get-Process vmmemWSA, WsaClient -ErrorAction SilentlyContinue) -and (Test-Path $wsaAlias)) {
    & $wsaAlias /shutdown | Out-Null
    for ($i = 0; $i -lt 30; $i++) {
        if (-not (Get-Process vmmemWSA, WsaClient -ErrorAction SilentlyContinue) -and ((Get-Service WsaService -ErrorAction SilentlyContinue).Status -eq 'Stopped')) {
            break
        }
        Start-Sleep -Milliseconds 500
    }
}

# 2. Preserve clean manifest backup once
if (-not (Test-Path $manifestBak)) {
    Copy-Item $manifestPath $manifestBak -Force
    Write-Host "Backed up original AppxManifest.xml -> AppxManifest.xml.bak_orig"
}

# 3. Clean obsolete pre-refactor patch/probe artifacts in D:\WSABuilds\WSA
$obsoletePatterns = @(
    'WsaAdbRow*',
    'WsaDumpDevRow*',
    'WsaFindToggle*',
    'WsaUiProbe*',
    'WsaInjector.obj',
    'WsaLoader.*',
    'WsaSettings.imp.exe',
    'WsaSettings.loader.exe',
    'WsaSettings.noop.exe',
    'WsaSettings.patched.exe',
    'WsaSettings.robust.exe',
    'WsaSettings.version.exe',
    'WsaSettings.vtest.exe'
)
$removedCount = 0
foreach ($pat in $obsoletePatterns) {
    Get-ChildItem -Path $wsaDir -Filter $pat -File -ErrorAction SilentlyContinue | ForEach-Object {
        Remove-Item $_.FullName -Force -ErrorAction SilentlyContinue
        $removedCount++
    }
}
Write-Host "Cleaned $removedCount obsolete patch/probe artifacts from $wsaDir"

# 4. Copy OpenWsaSettings runtime files into D:\WSABuilds\WSA\OpenWsaSettings\
if (Test-Path $targetAppDir) {
    Remove-Item $targetAppDir -Recurse -Force
}
New-Item -ItemType Directory -Force -Path $targetAppDir | Out-Null
Copy-Item (Join-Path $bin '*') $targetAppDir -Recurse -Force
Get-ChildItem -Path $targetAppDir -Filter '*.pdb' -Recurse -File -ErrorAction SilentlyContinue | Remove-Item -Force -ErrorAction SilentlyContinue
Remove-Item (Join-Path $targetAppDir 'OpenWsaSettings.pri') -Force -ErrorAction SilentlyContinue
Write-Host "Copied OpenWsaSettings WinUI 3 runtime -> $targetAppDir"

# Ensure WinUI 3 acrylic noise/assets exist at package root because resources.pri maps Files/Microsoft.UI.Xaml/Assets/* relative to package root
$srcMuiAssets = Join-Path $targetAppDir 'Microsoft.UI.Xaml\Assets'
$dstMuiAssets = Join-Path $wsaDir 'Microsoft.UI.Xaml\Assets'
if (Test-Path $srcMuiAssets) {
    New-Item -ItemType Directory -Force -Path $dstMuiAssets | Out-Null
    Copy-Item (Join-Path $srcMuiAssets '*') $dstMuiAssets -Recurse -Force
    Write-Host "Synced Microsoft.UI.Xaml\Assets -> $dstMuiAssets"
}

# 5. Build unified D:\WSABuilds\WSA\resources.pri (all original 59-language WSA strings + Images + WSAIcons + WinUI 3 XBFs)
$work = Join-Path $env:TEMP 'openwsa_official_pri_build'
if (Test-Path $work) { Remove-Item $work -Recurse -Force }
New-Item -ItemType Directory -Force -Path $work | Out-Null

$origPriTmp = Join-Path $work 'orig_wsa.pri'
$origDumpXml = Join-Path $work 'orig_pri_dump.xml'
Copy-Item $origPriBak $origPriTmp -Force
& $makepri dump /if $origPriTmp /of $origDumpXml /dt detailed /o | Out-Null
if ($LASTEXITCODE -ne 0) { throw "makepri dump failed with exit $LASTEXITCODE" }

$stage = Join-Path $work 'stage'
New-Item -ItemType Directory -Force -Path $stage | Out-Null

$pyScript = @'
import os, sys, shutil, xml.etree.ElementTree as ET
from xml.sax.saxutils import escape

dump_path, stage, wsa_dir, winui_dir = sys.argv[1:5]
tree = ET.parse(dump_path)
root = tree.getroot()

qset_map = {}
for qs in root.iter('QualifierSet'):
    idx = qs.attrib.get('index')
    if idx is not None:
        qset_map[idx] = {q.attrib['name']: q.attrib['value'] for q in qs.findall('Qualifier')}

by_lang = {}
rmap = root.find('ResourceMap')
res_subtree = next(s for s in rmap if s.tag == 'ResourceMapSubtree' and s.attrib.get('name') == 'Resources')
for nr in res_subtree.findall('NamedResource'):
    name = nr.attrib['name']
    for cand in nr.findall('Candidate'):
        qs_el = cand.find('QualifierSet')
        qidx = qs_el.attrib.get('index', '') if qs_el is not None else ''
        quals = qset_map.get(qidx, {})
        lang = quals.get('Language', quals.get('language', 'en-US'))
        val_el = cand.find('Value')
        if val_el is not None and val_el.text is not None:
            by_lang.setdefault(lang, {})[name] = val_el.text

hdr = '''<?xml version="1.0" encoding="utf-8"?>
<root>
  <resheader name="resmimetype"><value>text/microsoft-resx</value></resheader>
  <resheader name="version"><value>2.0</value></resheader>
  <resheader name="reader"><value>System.Resources.ResXResourceReader, System.Windows.Forms, Version=4.0.0.0, Culture=neutral, PublicKeyToken=b77a5c561934e089</value></resheader>
  <resheader name="writer"><value>System.Resources.ResXResourceWriter, System.Windows.Forms, Version=4.0.0.0, Culture=neutral, PublicKeyToken=b77a5c561934e089</value></resheader>
'''
for lang, kv in by_lang.items():
    ldir = os.path.join(stage, 'Strings', lang)
    os.makedirs(ldir, exist_ok=True)
    with open(os.path.join(ldir, 'Resources.resw'), 'w', encoding='utf-8') as f:
        f.write(hdr)
        for k, v in sorted(kv.items()):
            f.write(f'  <data name="{escape(k)}" xml:space="preserve"><value>{escape(v)}</value></data>\n')
        f.write('</root>\n')

shutil.copytree(os.path.join(wsa_dir, 'Images'), os.path.join(stage, 'Images'))
shutil.copytree(os.path.join(wsa_dir, 'Fonts'), os.path.join(stage, 'Fonts'))

for pri in ['Microsoft.UI.Xaml.Controls.pri', 'Microsoft.UI.pri', 'Microsoft.WindowsAppRuntime.pri']:
    src_pri = os.path.join(winui_dir, pri)
    if os.path.exists(src_pri):
        shutil.copy2(src_pri, os.path.join(stage, pri))
'@
$pyPath = Join-Path $work 'build_stage.py'
Set-Content -Path $pyPath -Value $pyScript -Encoding UTF8
& python $pyPath $origDumpXml $stage $wsaDir $targetAppDir
if ($LASTEXITCODE -ne 0) { throw "Python PRI stage build failed with exit $LASTEXITCODE" }

$priCfg = Join-Path $work 'priconfig.xml'
@"
<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<resources targetOsVersion="10.0.0" majorVersion="1">
  <index root="\" startIndexAt="\">
    <default>
      <qualifier name="Language" value="zh-CN"/>
      <qualifier name="Contrast" value="standard"/>
      <qualifier name="Scale" value="200"/>
      <qualifier name="HomeRegion" value="001"/>
      <qualifier name="TargetSize" value="256"/>
      <qualifier name="LayoutDirection" value="LTR"/>
      <qualifier name="Theme" value="dark"/>
      <qualifier name="AlternateForm" value=""/>
      <qualifier name="DXFeatureLevel" value="DX9"/>
      <qualifier name="Configuration" value=""/>
      <qualifier name="DeviceFamily" value="Universal"/>
      <qualifier name="Custom" value=""/>
    </default>
    <indexer-config type="folder" foldernameAsQualifier="true" filenameAsQualifier="true" qualifierDelimiter="."/>
    <indexer-config type="resw" convertDotsToSlashes="true" initialPath=""/>
    <indexer-config type="resjson" initialPath=""/>
    <indexer-config type="PRI"/>
  </index>
</resources>
"@ | Set-Content -Path $priCfg -Encoding UTF8

$newPri = Join-Path $work 'resources.pri'
& $makepri new /pr $stage /cf $priCfg /mn $manifestPath /in 'MicrosoftCorporationII.WindowsSubsystemForAndroid' /of $newPri /o | Out-Null
if ($LASTEXITCODE -ne 0) { throw "makepri new failed with exit $LASTEXITCODE" }
$destPri = Join-Path $wsaDir 'resources.pri'
$prevMappedPri = Join-Path $wsaDir 'resources.pri.prev_mapped'
Remove-Item $prevMappedPri -Force -ErrorAction SilentlyContinue
if (Test-Path $destPri) {
    Move-Item $destPri $prevMappedPri -Force
}
Copy-Item $newPri $destPri -Force
Remove-Item $prevMappedPri -Force -ErrorAction SilentlyContinue
Write-Host "Built and installed unified $destPri ($((Get-Item $destPri).Length) bytes)"

# 6. Update AppxManifest.xml cleanly from AppxManifest.xml.bak_orig: SettingsApp -> Windows.FullTrustApplication, remove WinUI 2.8 collision, bump Identity Revision only
$pkgInstalled = Get-AppxPackage MicrosoftCorporationII.WindowsSubsystemForAndroid -ErrorAction SilentlyContinue
$curRev = 0
if ($pkgInstalled -and $pkgInstalled.Version) {
    $curRev = ([version]$pkgInstalled.Version).Revision
}
$xmlText = Get-Content -Path $manifestBak -Raw -Encoding UTF8
$pattern = '<Application\s+Id="SettingsApp"\s+Executable="[^"]+"\s+EntryPoint="[^"]+">'
$replacement = '<Application Id="SettingsApp" Executable="OpenWsaSettings\OpenWsaSettings.exe" EntryPoint="Windows.FullTrustApplication">'
if ($xmlText -notmatch $pattern) {
    throw 'SettingsApp <Application> element not found in AppxManifest.xml.bak_orig'
}
$updatedXml = ([regex]$pattern).Replace($xmlText, $replacement, 1)
$updatedXml = [regex]::Replace($updatedXml, '(?m)^\s*<PackageDependency\s+Name="Microsoft\.UI\.Xaml\.2\.8"[^>]*/>\s*\r?\n?', '')
$idVerMatch = [regex]::Match($updatedXml, '(<Identity\b[^>]*\bVersion=")(\d+\.\d+\.\d+\.)(\d+)(")')
if ($idVerMatch.Success) {
    $baseRev = [int]$idVerMatch.Groups[3].Value
    $nextRev = ([Math]::Max($baseRev, $curRev)) + 1
    $updatedXml = ([regex]'(<Identity\b[^>]*\bVersion=")(\d+\.\d+\.\d+\.)(\d+)(")').Replace(
        $updatedXml,
        ($idVerMatch.Groups[1].Value + $idVerMatch.Groups[2].Value + $nextRev + $idVerMatch.Groups[4].Value),
        1
    )
}
$utf8NoBom = New-Object System.Text.UTF8Encoding($false)
[System.IO.File]::WriteAllText($manifestPath, $updatedXml, $utf8NoBom)
Write-Host "Updated AppxManifest.xml -> SettingsApp Executable=OpenWsaSettings\OpenWsaSettings.exe EntryPoint=Windows.FullTrustApplication"

# 7. Re-register official WSA package
Add-AppxPackage -Register $manifestPath -ForceApplicationShutdown -ForceUpdateFromAnyVersion -ErrorAction Stop
Write-Host 'Add-AppxPackage -Register (official WSA): OK'
Get-AppxPackage MicrosoftCorporationII.WindowsSubsystemForAndroid | Select-Object Name, PackageFullName, Version, InstallLocation, Status | Format-List
