# Packages ShvungUp v0.4.0 into clean portable & installable distribution archives in dist/
$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $MyInvocation.MyCommand.Path
$DistDir = Join-Path $Root "dist"
$StageDir = Join-Path $DistDir "ShvungUp-v0.4.0-win64"

if (Test-Path $StageDir) { Remove-Item -Recurse -Force $StageDir }
New-Item -ItemType Directory -Force -Path $StageDir | Out-Null
New-Item -ItemType Directory -Force -Path (Join-Path $StageDir "samples") | Out-Null

# Build release binary + run self-tests
& powershell -ExecutionPolicy Bypass -File (Join-Path $Root "build.ps1") -RunTests
if ($LASTEXITCODE -ne 0) { throw "Release build or self-tests failed!" }

Copy-Item (Join-Path $Root "build\shvungup.exe") (Join-Path $StageDir "shvungup.exe")
Copy-Item (Join-Path $Root "README.md") (Join-Path $StageDir "README.md")
Copy-Item (Join-Path $Root "LICENSE") (Join-Path $StageDir "LICENSE")
Copy-Item (Join-Path $Root "samples\ShvungUpDemo.apk") (Join-Path $StageDir "samples\ShvungUpDemo.apk")

# Normative Windows Setup & Uninstall helper scripts
@"
@echo off
"%~dp0shvungup.exe" --install
"@ | Set-Content -Encoding ASCII (Join-Path $StageDir "Install_ShvungUp.bat")

@"
@echo off
"%~dp0shvungup.exe" --uninstall
"@ | Set-Content -Encoding ASCII (Join-Path $StageDir "Uninstall_ShvungUp.bat")

@"
@echo off
"%~dp0shvungup.exe" --register-apk
pause
"@ | Set-Content -Encoding ASCII (Join-Path $StageDir "Register_APK_DoubleClick.bat")

@"
@echo off
"%~dp0shvungup.exe" "%~dp0samples\ShvungUpDemo.apk"
"@ | Set-Content -Encoding ASCII (Join-Path $StageDir "Run_Demo_App.bat")

$ZipPath = Join-Path $DistDir "ShvungUp-v0.4.0-win64.zip"
if (Test-Path $ZipPath) { Remove-Item -Force $ZipPath }
Compress-Archive -Path "$StageDir\*" -DestinationPath $ZipPath -CompressionLevel Optimal

# Package OPTIONAL Google Play / Store Extension (separate opt-in ZIP)
$PlayZipPath = Join-Path $DistDir "ShvungUp-PlayStore-Extension-v0.4.0.zip"
if (Test-Path $PlayZipPath) { Remove-Item -Force $PlayZipPath }
Compress-Archive -Path (Join-Path $Root "extensions\play-store-addon\*") -DestinationPath $PlayZipPath -CompressionLevel Optimal

# Package OPTIONAL Google Services (microG) Account & GPS Manager Extension (separate opt-in ZIP)
$MicrogZipPath = Join-Path $DistDir "ShvungUp-MicroG-Extension-v0.4.0.zip"
if (Test-Path $MicrogZipPath) { Remove-Item -Force $MicrogZipPath }
Compress-Archive -Path (Join-Path $Root "extensions\microg-addon\*") -DestinationPath $MicrogZipPath -CompressionLevel Optimal

Write-Host ("=== Core package ready:       {0} ({1:N2} MB) ===" -f $ZipPath, ((Get-Item $ZipPath).Length / 1MB)) -ForegroundColor Green
Write-Host ("=== Play Store Extension ZIP: {0} ({1:N1} KB) ===" -f $PlayZipPath, ((Get-Item $PlayZipPath).Length / 1KB)) -ForegroundColor Cyan
Write-Host ("=== microG Extension ZIP:     {0} ({1:N1} KB) ===" -f $MicrogZipPath, ((Get-Item $MicrogZipPath).Length / 1KB)) -ForegroundColor Cyan
