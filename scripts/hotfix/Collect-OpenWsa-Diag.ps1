<#
.SYNOPSIS
    OpenWsa Diagnostic Collector (Read-Only, Privacy-Safe)
    OpenWsa 一键只读诊断收集器（不收集个人隐私，方便提交 GitHub Issue）
#>
$ErrorActionPreference = 'SilentlyContinue'
$outFile = Join-Path ([Environment]::GetFolderPath('Desktop')) "OpenWsa_Diag_Report.txt"
$lines = New-Object System.Collections.Generic.List[string]
function Add-Line($s) { $lines.Add($s) }

Add-Line "=== OpenWsa Diagnostic Report ($(Get-Date -Format 'yyyy-MM-dd HH:mm:ss')) ==="
$os = Get-CimInstance Win32_OperatingSystem
$cs = Get-CimInstance Win32_ComputerSystem
$cpu = Get-CimInstance Win32_Processor | Select-Object -First 1
$gpus = Get-CimInstance Win32_VideoController

Add-Line "OS: $($os.Caption) | Build: $($os.BuildNumber) | Version: $($os.Version)"
Add-Line "CPU: $($cpu.Name) (Cores=$($cpu.NumberOfCores), Logical=$($cpu.NumberOfLogicalProcessors))"
Add-Line ("RAM: {0:N1} GB Total / {1:N1} GB Free" -f ($os.TotalVisibleMemorySize/1MB), ($os.FreePhysicalMemory/1MB))
Add-Line "HypervisorPresent: $($cs.HypervisorPresent)"
foreach ($g in $gpus) {
    Add-Line "GPU: $($g.Name) | Driver: $($g.DriverVersion) | Status: $($g.Status)"
}

Add-Line "`n=== Hyper-V Services ==="
foreach ($svcName in @('vmcompute', 'hns', 'WsaService')) {
    $s = Get-Service -Name $svcName
    Add-Line ("{0}: {1}" -f $svcName, $(if ($s) { "$($s.Status) ($($s.StartType))" } else { "NOT_FOUND" }))
}

Add-Line "`n=== OpenWsa Package & LocalCache ==="
$pkg = Get-AppxPackage -Name "OpenWsa.AndroidSubsystem"
if ($pkg) {
    Add-Line "Package: $($pkg.PackageFullName)"
    Add-Line "InstallLocation: $($pkg.InstallLocation)"
    $lc = Join-Path $env:LOCALAPPDATA "Packages\$($pkg.PackageFamilyName)\LocalCache"
    Add-Line "LocalCache exists: $(Test-Path $lc)"
    if (Test-Path $lc) {
        Get-ChildItem $lc -Force | ForEach-Object {
            Add-Line ("  LocalCache\{0} ({1} bytes)" -f $_.Name, $_.Length)
        }
    }
} else {
    Add-Line "Package: NOT_REGISTERED"
}

Add-Line "`n=== Recent OpenWsa Service & Client Logs ==="
$logCandidates = @(
    "C:\ProgramData\OpenWSA\WsaService.log",
    "C:\ProgramData\OpenWSA\hcs_create_config.json",
    (Join-Path $env:LOCALAPPDATA "Packages\OpenWsa.AndroidSubsystem_17vbp758a3vdj\LocalState\WsaClient.log"),
    (Join-Path $env:TEMP "WsaClient.log")
)
foreach ($lf in $logCandidates) {
    if (Test-Path $lf) {
        Add-Line "`n--- $lf (tail 40 lines) ---"
        Get-Content $lf -Tail 40 | ForEach-Object { Add-Line $_ }
    }
}

$lines | Set-Content -Path $outFile -Encoding UTF8
Write-Host "诊断报告已保存至桌面: $outFile" -ForegroundColor Green
Write-Host "你可以检查无误后将其粘贴到 GitHub Issue: https://github.com/Chanyouhi/OpenWsa/issues" -ForegroundColor Cyan
