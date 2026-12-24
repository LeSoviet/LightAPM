param(
    [string]$BackupDir = ""
)

$ErrorActionPreference = "Stop"

$Root = Split-Path $PSScriptRoot -Parent
$VersionHeader = Get-Content (Join-Path $Root "src\app_version.h") -Raw
if ($VersionHeader -notmatch 'LIGHTAPM_VERSION_ANSI\s+"([^"]+)"') {
    throw "Could not read LIGHTAPM_VERSION_ANSI from app_version.h"
}
$Version = $Matches[1]
Write-Output "LightAPM ${Version}: build + test + package"

Get-Process LightAPM -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Milliseconds 300

& cmd /c "`"$(Join-Path $Root 'scripts\build.bat')`""
if ($LASTEXITCODE -ne 0) { throw "Build failed" }

$Stage = Join-Path $env:TEMP "LightAPM-release-$Version"
if (Test-Path $Stage) { Remove-Item $Stage -Recurse -Force }
foreach ($Dir in @("scripts", "resources", "docs\screenshots", "src")) {
    New-Item -ItemType Directory -Force -Path (Join-Path $Stage $Dir) | Out-Null
}
Copy-Item (Join-Path $Root "build\LightAPM.exe") $Stage
Copy-Item (Join-Path $Root "scripts\*") (Join-Path $Stage "scripts")
Copy-Item (Join-Path $Root "resources\*") (Join-Path $Stage "resources") -Recurse
Copy-Item (Join-Path $Root "docs\screenshots\*") (Join-Path $Stage "docs\screenshots")
Copy-Item (Join-Path $Root "src\*") (Join-Path $Stage "src") -Recurse
Copy-Item (Join-Path $Root "README.md"), (Join-Path $Root "LICENSE") $Stage

$OutDir = if ($BackupDir) { $BackupDir } else { Join-Path $Root "dist" }
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$Zip = Join-Path $OutDir "LightAPM-v$Version-win64.zip"
if (Test-Path $Zip) { Remove-Item $Zip -Force }
Compress-Archive -Path (Join-Path $Stage "*") -DestinationPath $Zip
Remove-Item $Stage -Recurse -Force
$ZipHash = (Get-FileHash $Zip -Algorithm SHA256).Hash.ToLower()
Set-Content -Path "$Zip.sha256" -Value "$ZipHash  $(Split-Path $Zip -Leaf)" -Encoding ASCII
Write-Output "Package: $Zip"

$SetupSrc = Join-Path $Root "build\LightAPM-Setup.exe"
$Setup = Join-Path $OutDir "LightAPM-v$Version-Setup-win64.exe"
if (Test-Path $Setup) { Remove-Item $Setup -Force }
Copy-Item $SetupSrc $Setup
$SetupHash = (Get-FileHash $Setup -Algorithm SHA256).Hash.ToLower()
Set-Content -Path "$Setup.sha256" -Value "$SetupHash  $(Split-Path $Setup -Leaf)" -Encoding ASCII
Write-Output "Setup: $Setup"

if ($BackupDir) {
    $Backup = $BackupDir
    foreach ($Dir in @("build", "docs\screenshots", "scripts", "resources", "src")) {
        New-Item -ItemType Directory -Force -Path (Join-Path $Backup $Dir) | Out-Null
    }
    Copy-Item (Join-Path $Root "README.md"), (Join-Path $Root "LICENSE"), (Join-Path $Root ".gitignore") $Backup -Force
    Copy-Item (Join-Path $Root "build\LightAPM.exe") (Join-Path $Backup "build") -Force
    Copy-Item (Join-Path $Root "scripts\*") (Join-Path $Backup "scripts") -Force
    Copy-Item (Join-Path $Root "resources\*") (Join-Path $Backup "resources") -Recurse -Force
    Copy-Item (Join-Path $Root "docs\screenshots\*") (Join-Path $Backup "docs\screenshots") -Force
    Copy-Item (Join-Path $Root "src\*") (Join-Path $Backup "src") -Recurse -Force
    Copy-Item $Zip, "$Zip.sha256", $Setup, "$Setup.sha256" $Backup -Force
    Write-Output "Backup updated: $Backup"
}

Write-Output "DONE LightAPM $Version"
