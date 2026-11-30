# Packages OpenGesher into a clean, portable distribution archive in dist/
$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $MyInvocation.MyCommand.Path
$DistDir = Join-Path $Root "dist"
$StageDir = Join-Path $DistDir "OpenGesher-v0.3.0-win64"

if (Test-Path $StageDir) { Remove-Item -Recurse -Force $StageDir }
New-Item -ItemType Directory -Force -Path $StageDir | Out-Null
New-Item -ItemType Directory -Force -Path (Join-Path $StageDir "samples") | Out-Null

# Build release binary + run self-tests
& powershell -ExecutionPolicy Bypass -File (Join-Path $Root "build.ps1") -RunTests
if ($LASTEXITCODE -ne 0) { throw "Release build or self-tests failed!" }

Copy-Item (Join-Path $Root "build\opengesher.exe") (Join-Path $StageDir "opengesher.exe")
Copy-Item (Join-Path $Root "README.md") (Join-Path $StageDir "README.md")
Copy-Item (Join-Path $Root "LICENSE") (Join-Path $StageDir "LICENSE")
Copy-Item (Join-Path $Root "samples\OpenGesherDemo.apk") (Join-Path $StageDir "samples\OpenGesherDemo.apk")

# Convenient helper batch scripts for non-technical users
@"
@echo off
"%~dp0opengesher.exe" --register-apk
pause
"@ | Set-Content -Encoding ASCII (Join-Path $StageDir "Register_APK_DoubleClick.bat")

@"
@echo off
"%~dp0opengesher.exe" --unregister-apk
pause
"@ | Set-Content -Encoding ASCII (Join-Path $StageDir "Unregister_APK_DoubleClick.bat")

@"
@echo off
"%~dp0opengesher.exe" "%~dp0samples\OpenGesherDemo.apk"
"@ | Set-Content -Encoding ASCII (Join-Path $StageDir "Run_Demo_App.bat")

$ZipPath = Join-Path $DistDir "OpenGesher-v0.3.0-win64.zip"
if (Test-Path $ZipPath) { Remove-Item -Force $ZipPath }
Compress-Archive -Path "$StageDir\*" -DestinationPath $ZipPath -CompressionLevel Optimal

# Package OPTIONAL Google Play / Store Extension as a separate opt-in ZIP (NOT inside core!)
$ExtZipPath = Join-Path $DistDir "OpenGesher-PlayStore-Extension-v0.3.0.zip"
if (Test-Path $ExtZipPath) { Remove-Item -Force $ExtZipPath }
Compress-Archive -Path (Join-Path $Root "extensions\play-store-addon\*") -DestinationPath $ExtZipPath -CompressionLevel Optimal

$zipSz = (Get-Item $ZipPath).Length
$extSz = (Get-Item $ExtZipPath).Length
Write-Host ("=== Core package ready:      {0} ({1:N2} MB) ===" -f $ZipPath, ($zipSz / 1MB)) -ForegroundColor Green
Write-Host ("=== Optional extension ZIP:  {0} ({1:N1} KB) ===" -f $ExtZipPath, ($extSz / 1KB)) -ForegroundColor Cyan
