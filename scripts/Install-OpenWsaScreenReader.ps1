# OpenWsa Screen Reader installer (TalkBack + eSpeak Android TTS engine)
#
# Installs the two APKs over ADB into a running OpenWsa guest and turns on the
# Android accessibility stack the same way WsaClient.exe does when a Windows
# screen reader (Narrator / NVDA / JAWS) is running.
#
#   .\scripts\Install-OpenWsaScreenReader.ps1                  # install + enable (TTS locale from the guest)
#   .\scripts\Install-OpenWsaScreenReader.ps1 -Locale en-US    # force the TTS locale
#   .\scripts\Install-OpenWsaScreenReader.ps1 -NoEnable        # install only, do not touch settings
#   .\scripts\Install-OpenWsaScreenReader.ps1 -Uninstall       # disable + uninstall the packages
#
# APKs are expected in guest/a11y/apks/ (run guest/a11y/prepare_screen_reader_apks.sh first).
# This script only talks to 127.0.0.1:<Port>; it never touches the host OS state.

[CmdletBinding()]
param(
    [string]$AdbPath = '',
    [int]$Port = 58526,
    [string]$Locale = '',
    [switch]$SkipTalkBack,
    [switch]$SkipTts,
    [switch]$SkipTtsBridge,
    [string]$ProductTalkBackApk = '',
    [string]$ApkDir = '',
    [switch]$NoEnable,
    [switch]$Uninstall
)

$ErrorActionPreference = 'Stop'
$scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$repoRoot = Split-Path -Parent $scriptDir
$apkDir = if ($ApkDir) { $ApkDir } else { Join-Path $repoRoot 'guest\a11y\apks' }
$serial = "127.0.0.1:$Port"

# TalkBack ships under two ids. The AOSP//product build (what the official WSA shipped) is
# preferred; the Play/GMS build stays as the fallback for images that only have that one.
$talkBackPkgs = @('com.google.android.accessibility.talkback', 'com.google.android.marvin.talkback')
$talkBackPkg = 'com.google.android.marvin.talkback'
$ttsPkg = 'com.reecedunn.espeak'
$talkBackApk = Join-Path $apkDir 'android-accessibility-suite.apk'
$ttsApk = Join-Path $apkDir 'espeak.apk'
$ttsBridgePkg = 'org.openwsa.tts'
$ttsBridgeApk = Join-Path $apkDir 'openwsa-tts-engine.apk'

function Resolve-Adb {
    param([string]$Explicit)
    $candidates = @()
    if ($Explicit) { $candidates += $Explicit }
    $cmd = Get-Command adb.exe -ErrorAction SilentlyContinue
    if ($cmd) { $candidates += $cmd.Source }
    if ($env:LOCALAPPDATA) {
        $candidates += (Join-Path $env:LOCALAPPDATA 'Android\Sdk\platform-tools\adb.exe')
    }
    if ($env:ProgramFiles) {
        $candidates += (Join-Path $env:ProgramFiles 'Android\platform-tools\adb.exe')
    }
    $here = Split-Path -Parent $scriptDir
    $candidates += (Join-Path $here 'platform-tools\adb.exe')
    $candidates += (Join-Path $here 'adb.exe')
    foreach ($c in $candidates) {
        if ($c -and (Test-Path -LiteralPath $c)) { return (Resolve-Path -LiteralPath $c).Path }
    }
    throw "adb.exe not found. Pass -AdbPath <path to adb.exe>, or install Android platform-tools."
}

function Invoke-Adb {
    param([Parameter(ValueFromRemainingArguments = $true)][string[]]$ArgsList)
    $out = & $adb -s $serial @ArgsList 2>&1
    if ($LASTEXITCODE -ne 0) {
        throw ("adb " + ($ArgsList -join ' ') + " failed:`n" + ($out -join "`n"))
    }
    return $out
}

function Get-GuestSetting {
    param([string]$Namespace, [string]$Key)
    $value = (Invoke-Adb shell settings get $Namespace $Key) -join ''
    $value = $value.Trim()
    if (-not $value -or $value -eq 'null') { return '' }
    return $value
}

function Convert-ToIso3Locale {
    param([string]$Tag)
    $languageMap = @{
        'zh' = 'zho'; 'en' = 'eng'; 'ja' = 'jpn'; 'ko' = 'kor'; 'fr' = 'fra'; 'de' = 'deu'
        'es' = 'spa'; 'ru' = 'rus'; 'pt' = 'por'; 'it' = 'ita'; 'ar' = 'ara'; 'hi' = 'hin'
    }
    $countryMap = @{
        'CN' = 'CHN'; 'TW' = 'TWN'; 'HK' = 'HKG'; 'MO' = 'MAC'; 'SG' = 'SGP'
        'US' = 'USA'; 'GB' = 'GBR'; 'JP' = 'JPN'; 'KR' = 'KOR'; 'DE' = 'DEU'
        'FR' = 'FRA'; 'ES' = 'ESP'; 'RU' = 'RUS'; 'BR' = 'BRA'
    }
    $parts = $Tag -split '[-_]'
    $lang = ''
    $country = ''
    if ($parts.Count -ge 1 -and $languageMap.ContainsKey($parts[0].ToLowerInvariant())) {
        $lang = $languageMap[$parts[0].ToLowerInvariant()]
    }
    if ($parts.Count -ge 2 -and $countryMap.ContainsKey($parts[1].ToUpperInvariant())) {
        $country = $countryMap[$parts[1].ToUpperInvariant()]
    }
    if (-not $lang) { throw "Unsupported -Locale '$Tag' (expected something like zh-CN or en-US)." }
    return @{ Language = $lang; Country = $country; Tag = $Tag }
}

Write-Output '== OpenWsa screen reader installer =='
$adb = Resolve-Adb -Explicit $AdbPath
Write-Output "adb   : $adb"
Write-Output "guest : $serial"

& $adb connect $serial | Out-Null
$state = ''
for ($i = 0; $i -lt 30; $i++) {
    $state = (& $adb -s $serial get-state 2>&1) -join ''
    if ($state -match 'device') { break }
    Start-Sleep -Seconds 1
}
if ($state -notmatch 'device') {
    throw "Guest not reachable at $serial. Start OpenWsa first, check 'adb devices', and make sure the ADB proxy is listening on port $Port."
}
Write-Output 'guest : connected'

if ($Uninstall) {
    Write-Output '-- Uninstalling --'
    try {
        # 'settings put' with an empty value is not representable over 'adb shell', use delete instead
        Invoke-Adb shell settings delete secure enabled_accessibility_services | Out-Null
        Invoke-Adb shell settings put secure accessibility_enabled 0 | Out-Null
        Invoke-Adb shell settings put secure touch_exploration_enabled 0 | Out-Null
        Invoke-Adb shell settings put secure openwsa_screen_reader_enabled 0 | Out-Null
    } catch {
        Write-Warning "Could not clear accessibility settings: $($_.Exception.Message)"
    }
    foreach ($pkg in ($talkBackPkgs + @($ttsPkg, $ttsBridgePkg))) {
        $present = (Invoke-Adb shell pm list packages $pkg) -join ''
        if ($present -match [regex]::Escape($pkg)) {
            Write-Output "  removing $pkg"
            Invoke-Adb uninstall $pkg | Out-Null
        } else {
            Write-Output "  $pkg not installed"
        }
    }
    Write-Output 'Done. Restart OpenWsa so the accessibility manager reloads its service list.'
    return
}

if (-not $SkipTalkBack -and -not (Test-Path -LiteralPath $talkBackApk)) {
    throw "Missing $talkBackApk - run guest/a11y/prepare_screen_reader_apks.sh first."
}
if (-not $SkipTts -and -not (Test-Path -LiteralPath $ttsApk)) {
    throw "Missing $ttsApk - run guest/a11y/prepare_screen_reader_apks.sh first."
}

function Get-InstalledTalkBackComponents {
    $found = @()
    foreach ($pkg in $talkBackPkgs) {
        $present = ((Invoke-Adb shell pm list packages $pkg) -join '')
        if ($present -match [regex]::Escape($pkg)) {
            $found += ($pkg + '/' + $pkg + '.TalkBackService')
        }
    }
    return $found
}

if (-not $SkipTalkBack) {
    if ($ProductTalkBackApk) {
        if (-not (Test-Path -LiteralPath $ProductTalkBackApk)) {
            throw "Missing product TalkBack APK: $ProductTalkBackApk"
        }
        Write-Output "  installing product TalkBack from $ProductTalkBackApk"
        Invoke-Adb install -r $ProductTalkBackApk | Out-Null
    } else {
        $existingTalkBack = Get-InstalledTalkBackComponents
        if ($existingTalkBack.Count -gt 0) {
            Write-Output ("  TalkBack already installed: " + ($existingTalkBack -join ', '))
        } else {
            Write-Output "  installing TalkBack ($talkBackPkg)"
            Invoke-Adb install -r $talkBackApk | Out-Null
        }
    }
}
if (-not $SkipTts) {
    Write-Output "  installing eSpeak TTS ($ttsPkg)"
    Invoke-Adb install -r $ttsApk | Out-Null
}
if (-not $SkipTtsBridge) {
    if (Test-Path -LiteralPath $ttsBridgeApk) {
        Write-Output "  installing OpenWsa TTS bridge ($ttsBridgePkg)"
        Invoke-Adb install -r $ttsBridgeApk | Out-Null
    } else {
        Write-Warning "Missing $ttsBridgeApk - build it with build_tts_engine.sh to get Windows voices via Tolk"
    }
}

if ($NoEnable) {
    Write-Output 'APKs installed; -NoEnable given, settings left untouched.'
    return
}

# --- Enable the accessibility service, keeping services the user already had ---
$services = @()
$current = Get-GuestSetting -Namespace secure -Key enabled_accessibility_services
if ($current) {
    $services += ($current -split ':' | Where-Object { $_.Trim() } | ForEach-Object { $_.Trim() })
}
$talkBackComponents = Get-InstalledTalkBackComponents
foreach ($component in $talkBackComponents) {
    if ($services -notcontains $component) {
        $services += $component
    }
}
if ($services.Count -eq 0) {
    throw "TalkBack is not installed and no other spoken accessibility service exists; nothing to enable."
}
$joined = ($services -join ':')
Write-Output "  enabling accessibility services: $joined"
Invoke-Adb shell settings put secure enabled_accessibility_services $joined | Out-Null
Invoke-Adb shell settings put secure accessibility_enabled 1 | Out-Null
Invoke-Adb shell settings put secure touch_exploration_enabled 1 | Out-Null
Invoke-Adb shell settings put secure openwsa_screen_reader_enabled 1 | Out-Null

# --- Point the system at a TTS engine that exists on this image ---------------
$engines = ((Invoke-Adb shell pm list packages com.google.android.tts) -join '')
$bridgeList = ((Invoke-Adb shell pm list packages $ttsBridgePkg) -join '')
$chosenTts = ''
if ($bridgeList -match [regex]::Escape($ttsBridgePkg)) {
    # Windows voices through Tolk: same idea as WSA, but the user's own screen reader speaks.
    $chosenTts = $ttsBridgePkg
} elseif ($engines -match 'com\.google\.android\.tts') {
    $chosenTts = 'com.google.android.tts'
} elseif (((Invoke-Adb shell pm list packages $ttsPkg) -join '') -match [regex]::Escape($ttsPkg)) {
    $chosenTts = $ttsPkg
}
if ($chosenTts) {
    Write-Output "  default TTS engine: $chosenTts"
    Invoke-Adb shell settings put secure tts_default_synth $chosenTts | Out-Null
} else {
    Write-Warning 'No TTS engine found; TalkBack will stay silent until one is installed.'
}

$localeTag = $Locale
if (-not $localeTag) {
    $localeTag = (Get-GuestSetting -Namespace system -Key system_locales)
    if (-not $localeTag) { $localeTag = 'zh-CN' }
    $localeTag = ($localeTag -split ',')[0].Trim()
}
try {
    $iso = Convert-ToIso3Locale -Tag $localeTag
    Write-Output "  TTS locale: $($iso.Tag) ($($iso.Language)/$($iso.Country))"
    Invoke-Adb shell settings put secure tts_default_lang $iso.Language | Out-Null
    if ($iso.Country) {
        Invoke-Adb shell settings put secure tts_default_country $iso.Country | Out-Null
    }
} catch {
    Write-Warning $_.Exception.Message
}

# --- Verify ------------------------------------------------------------------
Write-Output ''
Write-Output '-- Verification --'
$checks = @(
    @{ n = 'enabled_accessibility_services'; v = Get-GuestSetting secure enabled_accessibility_services },
    @{ n = 'accessibility_enabled';          v = Get-GuestSetting secure accessibility_enabled },
    @{ n = 'touch_exploration_enabled';      v = Get-GuestSetting secure touch_exploration_enabled },
    @{ n = 'tts_default_synth';              v = Get-GuestSetting secure tts_default_synth },
    @{ n = 'tts_default_lang';               v = Get-GuestSetting secure tts_default_lang }
)
foreach ($c in $checks) {
    Write-Output ("  {0,-32} = {1}" -f $c.n, $c.v)
}
$dumpsys = (Invoke-Adb shell dumpsys accessibility) -join "`n"
$hit = ($dumpsys -split "`n" | Select-String -Pattern 'TalkBack|Bound services|Enabled services' | Select-Object -First 6)
if ($hit) {
    Write-Output ''
    Write-Output '  dumpsys accessibility (excerpt):'
    $hit | ForEach-Object { Write-Output ("    " + $_.Line.Trim()) }
}

Write-Output ''
Write-Output 'Done. TalkBack should announce itself now.'
Write-Output 'Notes:'
Write-Output '  * OpenWsa enables/disables this automatically with the Windows screen reader.'
Write-Output '  * Keyboard: Tab moves accessibility focus, arrows navigate, Enter activates.'
Write-Output '  * To undo everything: .\scripts\Install-OpenWsaScreenReader.ps1 -Uninstall'
