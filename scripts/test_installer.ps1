# Installs and uninstalls the built setup into temporary folders (sandbox mode,
# no system registration or elevation) and checks payload, shortcuts, cleanup
# and the automatic elevated-continuation path.
$ErrorActionPreference = "Stop"

$Root = Split-Path $PSScriptRoot -Parent
$Setup = Join-Path $Root "build\LightAPM-Setup.exe"
$BuiltExe = Join-Path $Root "build\LightAPM.exe"
if (-not (Test-Path $Setup)) { throw "Missing $Setup; run scripts\build.bat first" }
if (-not (Test-Path $BuiltExe)) { throw "Missing $BuiltExe; run scripts\build.bat first" }

$VersionHeader = Get-Content (Join-Path $Root "src\app_version.h") -Raw
if ($VersionHeader -notmatch 'LIGHTAPM_VERSION_ANSI\s+"([^"]+)"') {
    throw "Could not read LIGHTAPM_VERSION_ANSI from app_version.h"
}
$Version = $Matches[1]

$Tmp = Join-Path ([IO.Path]::GetTempPath()) ("LightAPM-install-test-" + [guid]::NewGuid().ToString("N"))
$Tmp2 = Join-Path ([IO.Path]::GetTempPath()) ("LightAPM-continue-test-" + [guid]::NewGuid().ToString("N"))
$DataDir = Join-Path $env:APPDATA "LightAPM"
$Sentinel = Join-Path $DataDir "installer-test-sentinel.tmp"
$DesktopLink = Join-Path ([Environment]::GetFolderPath("Desktop")) "LightAPM.lnk"
$StartLink = Join-Path ([Environment]::GetFolderPath("Programs")) "LightAPM.lnk"
$HkcuUninstallKey = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\LightAPM"
$RunKey = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Run"
$TempUninstaller = Join-Path ([IO.Path]::GetTempPath()) "LightAPMUninstall.exe"
$BackupDir = Join-Path ([IO.Path]::GetTempPath()) ("LightAPM-link-backup-" + [guid]::NewGuid().ToString("N"))
$InstallArgs1 = "--dir `"$Tmp`""
$InstallArgs2 = "--dir `"$Tmp2`""

$failed = 0
function Check([bool]$ok, [string]$name) {
    if (-not $ok) { $script:failed++ }
    Write-Output ("{0} {1}" -f $(if ($ok) { "PASS" } else { "FAIL" }), $name)
}
function Invoke-Setup([string]$Arguments) {
    $p = Start-Process -FilePath $Setup -ArgumentList $Arguments -Wait -PassThru
    return $p.ExitCode
}
function Wait-Until([scriptblock]$Condition, [int]$TimeoutMs = 15000) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    while ($sw.ElapsedMilliseconds -lt $TimeoutMs) {
        if (& $Condition) { return $true }
        Start-Sleep -Milliseconds 100
    }
    return [bool](& $Condition)
}
function Get-Sha256([string]$Path) {
    return (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLower()
}

$createdDataDir = $false
$hadRunValue = $false
$runValue = $null
$hadDesktopLink = Test-Path $DesktopLink
$hadStartLink = Test-Path $StartLink
New-Item -ItemType Directory -Force -Path $BackupDir | Out-Null
try {
    if ($hadDesktopLink) { Copy-Item -LiteralPath $DesktopLink (Join-Path $BackupDir "desktop.lnk") -Force }
    if ($hadStartLink) { Copy-Item -LiteralPath $StartLink (Join-Path $BackupDir "start.lnk") -Force }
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
    $hadHkcuUninstall = Test-Path $HkcuUninstallKey
    $hkcuLocationBefore = $null
    if ($hadHkcuUninstall) {
        $hkcuLocationBefore = (Get-ItemProperty -Path $HkcuUninstallKey -ErrorAction SilentlyContinue).InstallLocation
    }

    # --- Sandboxed unattended install / uninstall -----------------------------
    $rc = Invoke-Setup "--unattended $InstallArgs1 --no-system"
    Check ($rc -eq 0) "unattended install exits 0"
    if ($rc -ne 0 -and (Get-Process LightAPM -ErrorAction SilentlyContinue)) {
        Write-Output "A running LightAPM instance may be blocking the install; quit it and retry."
    }
    $installedExe = Join-Path $Tmp "LightAPM.exe"
    Check (Test-Path $installedExe) "LightAPM.exe is installed"
    Check ((Test-Path $installedExe) -and ((Get-Sha256 $installedExe) -eq (Get-Sha256 $BuiltExe))) "installed payload matches build\LightAPM.exe"
    Check (Test-Path (Join-Path $Tmp "Uninstall.exe")) "Uninstall.exe is installed"
    $hkcuUnchanged = (Test-Path $HkcuUninstallKey) -eq $hadHkcuUninstall
    if ($hkcuUnchanged -and $hadHkcuUninstall) {
        $hkcuUnchanged = (Get-ItemProperty -Path $HkcuUninstallKey -ErrorAction SilentlyContinue).InstallLocation -eq $hkcuLocationBefore
    }
    Check $hkcuUnchanged "sandbox install leaves any existing HKCU Uninstall entry untouched"
    Write-Output "SKIP HKLM Uninstall registration (requires an elevated real install; sandbox test uses --no-system)"
    Check (Test-Path $DesktopLink) "Desktop shortcut exists"
    Check (Test-Path $StartLink) "Start menu shortcut exists"
    Check (Test-Path $Sentinel) "sentinel survives install"

    $rc = Invoke-Setup "--uninstall --unattended $InstallArgs1 --no-system"
    Check ($rc -eq 0) "unattended uninstall exits 0"
    Check (Wait-Until { -not (Test-Path $Tmp) }) "install folder is gone"
    Check (-not (Test-Path $DesktopLink)) "Desktop shortcut is gone"
    Check (-not (Test-Path $StartLink)) "Start menu shortcut is gone"
    Check (Test-Path $Sentinel) "sentinel survives uninstall without --remove-data"
    Check (Wait-Until { -not (Test-Path $TempUninstaller) } 6000) "temp uninstaller self-deleted"

    # --- Elevated continuation: no second click, lands on Done ---------------
    $ui = Start-Process -FilePath $Setup -ArgumentList "--elevated --continue $InstallArgs2 --no-shortcuts --no-launch --no-system" -PassThru
    $reached = Wait-Until { Test-Path (Join-Path $Tmp2 "LightAPM.exe") } 10000
    Check ($reached -and -not $ui.HasExited) "continue flow installs automatically without a second click"
    $ui.Refresh()
    $titleOk = $false
    $hwnd = [IntPtr]::Zero
    if (Wait-Until { $ui.Refresh(); $ui.MainWindowHandle -ne [IntPtr]::Zero } 5000) {
        $ui.Refresh()
        $hwnd = $ui.MainWindowHandle
        $titleOk = $ui.MainWindowTitle -eq "LightAPM Setup"
    }
    Check $titleOk "continue flow shows the setup window Done state"
    if ($hwnd -ne [IntPtr]::Zero) {
        Add-Type -Namespace LightApmTest -Name Native -MemberDefinition @'
[DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr hWnd, uint Msg, IntPtr wParam, IntPtr lParam);
'@ -ErrorAction SilentlyContinue
        [LightApmTest.Native]::PostMessageW($hwnd, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null
    }
    Check ($ui.WaitForExit(5000) -and $ui.ExitCode -eq 0) "setup closes cleanly from Done"
    Check ((Test-Path (Join-Path $Tmp2 "LightAPM.exe")) -and ((Get-Sha256 (Join-Path $Tmp2 "LightAPM.exe")) -eq (Get-Sha256 $BuiltExe))) "continue flow wrote the payload"

    $rc = Invoke-Setup "--elevated --uninstall --continue $InstallArgs2 --no-system"
    Check ($rc -eq 0) "continue uninstall exits 0"
    Check (Wait-Until { -not (Test-Path $Tmp2) }) "continue uninstall removes the install folder"
    Check (Wait-Until { -not (Test-Path $TempUninstaller) } 6000) "continue temp uninstaller self-deleted"
    Check ($Version -match '^\d+\.\d+\.\d+$') "version read from app_version.h ($Version)"
} finally {
    # Try to finish any interrupted install before restoring the environment.
    if ((Test-Path (Join-Path $Tmp "LightAPM.exe")) -or (Test-Path (Join-Path $Tmp2 "LightAPM.exe"))) {
        try { Invoke-Setup "--uninstall --unattended $InstallArgs1 --no-system" | Out-Null } catch {}
        try { Invoke-Setup "--elevated --uninstall --continue $InstallArgs2 --no-system" | Out-Null } catch {}
        Wait-Until { -not (Test-Path $Tmp) -and -not (Test-Path $Tmp2) } 5000 | Out-Null
    }
    if (Test-Path $Tmp) { Remove-Item -LiteralPath $Tmp -Recurse -Force -ErrorAction SilentlyContinue }
    if (Test-Path $Tmp2) { Remove-Item -LiteralPath $Tmp2 -Recurse -Force -ErrorAction SilentlyContinue }
    if ($hadDesktopLink) {
        Copy-Item -LiteralPath (Join-Path $BackupDir "desktop.lnk") $DesktopLink -Force -ErrorAction SilentlyContinue
    } elseif (Test-Path $DesktopLink) {
        Remove-Item -LiteralPath $DesktopLink -Force -ErrorAction SilentlyContinue
    }
    if ($hadStartLink) {
        Copy-Item -LiteralPath (Join-Path $BackupDir "start.lnk") $StartLink -Force -ErrorAction SilentlyContinue
    } elseif (Test-Path $StartLink) {
        Remove-Item -LiteralPath $StartLink -Force -ErrorAction SilentlyContinue
    }
    Remove-Item -LiteralPath $BackupDir -Recurse -Force -ErrorAction SilentlyContinue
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
