# OpenGesher Optional Extension: Google Play / App Store Downloader
# Opt-in only — NOT bundled in the store-free OpenGesher core!
param(
    [string]$Query = ""
)

$ErrorActionPreference = "Stop"
$Host.UI.RawUI.WindowTitle = "OpenGesher - Optional Google Play / Store Extension"

$DownloadsDir = Join-Path $env:LOCALAPPDATA "OpenGesher\downloads"
New-Item -ItemType Directory -Force -Path $DownloadsDir | Out-Null

# Locate opengesher.exe (either alongside extension or in build/dist)
function Find-OpenGesherExe {
    $here = Split-Path -Parent $MyInvocation.MyCommand.Path
    $candidates = @(
        (Join-Path $here "..\..\opengesher.exe"),
        (Join-Path $here "..\..\build\opengesher.exe"),
        (Join-Path $env:LOCALAPPDATA "OpenGesher\opengesher.exe")
    )
    foreach ($c in $candidates) {
        if (Test-Path $c) { return (Resolve-Path $c).Path }
    }
    $cmd = Get-Command opengesher.exe -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    return $null
}

function Extract-PackageId([string]$inputStr) {
    $s = $inputStr.Trim()
    if ($s -match '[?&]id=([a-zA-Z0-9._]+)') { return $Matches[1] }
    if ($s -match '^[a-zA-Z][a-zA-Z0-9_]*(\.[a-zA-Z0-9_]+)+$') { return $s }
    return $null
}

function Download-FromFDroid([string]$pkg) {
    $apiUrl = "https://f-droid.org/api/v1/packages/$pkg"
    Write-Host "Checking open-source repository for $pkg ..." -ForegroundColor Cyan
    $meta = Invoke-RestMethod -Uri $apiUrl -Headers @{ "User-Agent" = "OpenGesher-PlayExt/0.3" } -TimeoutSec 20
    $ver = $meta.suggestedVersionCode
    $apkUrl = "https://f-droid.org/repo/${pkg}_${ver}.apk"
    $outPath = Join-Path $DownloadsDir "${pkg}_${ver}.apk"
    Write-Host "Downloading $apkUrl ..." -ForegroundColor Green
    Invoke-WebRequest -Uri $apkUrl -OutFile $outPath -Headers @{ "User-Agent" = "OpenGesher-PlayExt/0.3" }
    return $outPath
}

function Install-AuroraStore {
    Write-Host "`nInstalling Aurora Store (official open-source Google Play client)..." -ForegroundColor Yellow
    $apk = Download-FromFDroid "com.aurora.store"
    Write-Host "Downloaded Aurora Store APK: $apk" -ForegroundColor Green
    $exe = Find-OpenGesherExe
    if ($exe) {
        Write-Host "Launching Aurora Store in OpenGesher..." -ForegroundColor Cyan
        Start-Process -FilePath $exe -ArgumentList "`"$apk`""
    } else {
        Write-Host "Open this APK with opengesher.exe: $apk" -ForegroundColor Yellow
    }
}

Write-Host "==========================================================" -ForegroundColor Cyan
Write-Host "  OpenGesher - Optional Google Play / Store Extension" -ForegroundColor White
Write-Host "  (Opt-in add-on; respects Windows TLS & Proxy settings)" -ForegroundColor Gray
Write-Host "==========================================================" -ForegroundColor Cyan

if (-not $Query) {
    Write-Host ""
    Write-Host "  [1] Install Aurora Store (Google Play Client APK)"
    Write-Host "  [2] Download & Run APK by Google Play URL or Package ID"
    Write-Host "  [3] Open Google Play Store in Browser"
    Write-Host "  [4] Open Downloads Folder ($DownloadsDir)"
    Write-Host "  [Q] Quit"
    Write-Host ""
    $choice = Read-Host "Choose option"
    switch ($choice.ToUpper()) {
        "1" { Install-AuroraStore; Read-Host "Press Enter to close"; exit 0 }
        "2" { $Query = Read-Host "Paste Google Play URL or package ID (e.g. com.darkempire78.opencalculator)" }
        "3" { Start-Process "https://play.google.com/store/apps"; exit 0 }
        "4" { Start-Process explorer.exe $DownloadsDir; exit 0 }
        default { exit 0 }
    }
}

$pkg = Extract-PackageId $Query
if (-not $pkg) {
    Write-Host "Could not extract a valid Android package ID from: $Query" -ForegroundColor Red
    Read-Host "Press Enter to close"
    exit 1
}

Write-Host "Target Package ID: $pkg" -ForegroundColor Green
try {
    $apkPath = Download-FromFDroid $pkg
    Write-Host "Saved APK: $apkPath" -ForegroundColor Green
    $exe = Find-OpenGesherExe
    if ($exe) {
        Start-Process -FilePath $exe -ArgumentList "`"$apkPath`""
    }
} catch {
    Write-Host "`nPackage '$pkg' is not on F-Droid (Play-only proprietary app)." -ForegroundColor Yellow
    Write-Host "You can install it via Aurora Store [Option 1] or view its Play Store page:" -ForegroundColor Gray
    Write-Host "  https://play.google.com/store/apps/details?id=$pkg" -ForegroundColor Cyan
    $openWeb = Read-Host "Open Play Store page / Install Aurora Store? (A=Aurora / W=Web / N=Cancel)"
    if ($openWeb.ToUpper() -eq "A") {
        Install-AuroraStore
    } elseif ($openWeb.ToUpper() -eq "W") {
        Start-Process "https://play.google.com/store/apps/details?id=$pkg"
    }
}

Read-Host "`nPress Enter to close"
