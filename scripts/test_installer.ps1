# Installs and uninstalls the built setup into a temporary folder and checks cleanup.
$ErrorActionPreference = "Stop"

$Root = Split-Path $PSScriptRoot -Parent
$Setup = Join-Path $Root "build\LightAPM-Setup.exe"
if (-not (Test-Path $Setup)) { throw "Missing $Setup; run scripts\build.bat first" }

$VersionHeader = Get-Content (Join-Path $Root "src\app_version.h") -Raw
if ($VersionHeader -notmatch 'LIGHTAPM_VERSION_ANSI\s+"([^"]+)"') {
    throw "Could not read LIGHTAPM_VERSION_ANSI from app_version.h"
}
$Version = $Matches[1]

$Tmp = Join-Path ([IO.Path]::GetTempPath()) ("LightAPM-install-test-" + [guid]::NewGuid().ToString("N"))
$DataDir = Join-Path $env:APPDATA "LightAPM"
$Sentinel = Join-Path $DataDir "installer-test-sentinel.tmp"
$DesktopLink = Join-Path ([Environment]::GetFolderPath("Desktop")) "LightAPM.lnk"
$StartLink = Join-Path ([Environment]::GetFolderPath("Programs")) "LightAPM.lnk"
$UninstallKey = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\LightAPM"
$RunKey = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Run"
$InstallArg = "--install-dir=`"$Tmp`""

$failed = 0
function Check([bool]$ok, [string]$name) {
    if (-not $ok) { $script:failed++ }
    Write-Output ("{0} {1}" -f $(if ($ok) { "PASS" } else { "FAIL" }), $name)
}
function Invoke-Setup([string]$Arguments) {
    $p = Start-Process -FilePath $Setup -ArgumentList $Arguments -Wait -PassThru
    return $p.ExitCode
}

$createdDataDir = $false
$hadRunValue = $false
$runValue = $null
try {
    if (-not (Test-Path $DataDir)) {
        New-Item -ItemType Directory -Force -Path $DataDir | Out-Null
        $createdDataDir = $true
    }
    Set-Content -Path $Sentinel -Value "sentinel" -Encoding ASCII
    $runProps = Get-ItemProperty -Path $RunKey -ErrorAction SilentlyContinue
    if ($runProps -and ($runProps.PSObject.Properties.Name -contains "LightAPM")) {
        $hadRunValue = $true
        $runValue = $runProps.LightAPM
    }

    $rc = Invoke-Setup "--quiet $InstallArg"
    Check ($rc -eq 0) "quiet install exits 0"
    if ($rc -ne 0 -and (Get-Process LightAPM -ErrorAction SilentlyContinue)) {
        Write-Output "A running LightAPM instance may be blocking the install; quit it and retry."
    }
    Check (Test-Path (Join-Path $Tmp "LightAPM.exe")) "LightAPM.exe is installed"
    Check (Test-Path (Join-Path $Tmp "Uninstall.exe")) "Uninstall.exe is installed"
    $entry = Get-ItemProperty -Path $UninstallKey -ErrorAction SilentlyContinue
    Check ($null -ne $entry) "HKCU Uninstall entry exists"
    Check ($entry.DisplayVersion -eq $Version) "DisplayVersion matches app_version.h ($Version)"
    Check ($entry.DisplayName -eq "LightAPM") "DisplayName is LightAPM"
    Check ($entry.InstallLocation -eq $Tmp) "InstallLocation matches install dir"
    Check (Test-Path $DesktopLink) "Desktop shortcut exists"
    Check (Test-Path $StartLink) "Start menu shortcut exists"
    Check (Test-Path $Sentinel) "sentinel survives install"

    $rc = Invoke-Setup "--uninstall --quiet $InstallArg"
    Check ($rc -eq 0) "quiet uninstall exits 0"
    Check (-not (Test-Path $Tmp)) "install folder is gone"
    Check (-not (Test-Path $DesktopLink)) "Desktop shortcut is gone"
    Check (-not (Test-Path $StartLink)) "Start menu shortcut is gone"
    Check (-not (Test-Path $UninstallKey)) "HKCU Uninstall entry is gone"
    Check (Test-Path $Sentinel) "sentinel survives uninstall without --remove-data"
} finally {
    if ((Test-Path $UninstallKey) -or (Test-Path (Join-Path $Tmp "LightAPM.exe"))) {
        try { Invoke-Setup "--uninstall --quiet $InstallArg" | Out-Null } catch {}
    }
    if (Test-Path $Tmp) { Remove-Item -LiteralPath $Tmp -Recurse -Force -ErrorAction SilentlyContinue }
    if (Test-Path $DesktopLink) { Remove-Item -LiteralPath $DesktopLink -Force -ErrorAction SilentlyContinue }
    if (Test-Path $StartLink) { Remove-Item -LiteralPath $StartLink -Force -ErrorAction SilentlyContinue }
    if (Test-Path $Sentinel) { Remove-Item -LiteralPath $Sentinel -Force -ErrorAction SilentlyContinue }
    if ($createdDataDir -and (Test-Path $DataDir) -and -not (Get-ChildItem -LiteralPath $DataDir -Force)) {
        Remove-Item -LiteralPath $DataDir -Force -ErrorAction SilentlyContinue
    }
    if ($hadRunValue) {
        if (-not (Test-Path $RunKey)) { New-Item -Force -Path $RunKey | Out-Null }
        Set-ItemProperty -Path $RunKey -Name "LightAPM" -Value $runValue
    }
}
if ($failed) { exit 1 }
Write-Output "TEST_INSTALLER_OK"
