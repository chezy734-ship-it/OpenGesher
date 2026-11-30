# ShvungUp Optional Extension: Google Services / microG Account & Location Manager
$ErrorActionPreference = "Stop"
$Host.UI.RawUI.WindowTitle = "ShvungUp - Google Services (microG) Manager"

$SysDir = Join-Path $env:LOCALAPPDATA "ShvungUp\apps\_system"
$DownloadsDir = Join-Path $env:LOCALAPPDATA "ShvungUp\downloads"
New-Item -ItemType Directory -Force -Path $SysDir | Out-Null
New-Item -ItemType Directory -Force -Path $DownloadsDir | Out-Null

$AccFile = Join-Path $SysDir "google_account.ini"
$LocFile = Join-Path $SysDir "location.ini"

Write-Host "==========================================================" -ForegroundColor Cyan
Write-Host "  ShvungUp - Google Services / microG Configuration" -ForegroundColor White
Write-Host "==========================================================" -ForegroundColor Cyan
Write-Host ""
Write-Host "  [1] Set Google Account Profile (for GoogleSignIn & AccountManager)"
Write-Host "  [2] Clear Google Account (Sign Out / Anonymous Mode)"
Write-Host "  [3] Set Custom GPS Coordinates (for FusedLocation / Maps / Waze)"
Write-Host "  [4] Download Official microG Services Core (GmsCore APK)"
Write-Host "  [Q] Quit"
Write-Host ""

$choice = Read-Host "Choose option"
switch ($choice.ToUpper()) {
    "1" {
        $email = Read-Host "Google Email (e.g. user@gmail.com)"
        $name  = Read-Host "Display Name"
        if ($email) {
            "email=$email`nname=$name`nid=microg-$([guid]::NewGuid().ToString('N').Substring(0,12))" |
                Set-Content -Encoding UTF8 $AccFile
            Write-Host "[OK] Saved Google Account ($email). Reopen ShvungUp to apply." -ForegroundColor Green
        }
    }
    "2" {
        if (Test-Path $AccFile) { Remove-Item -Force $AccFile }
        Write-Host "[OK] Signed out. Apps will run in anonymous mode." -ForegroundColor Yellow
    }
    "3" {
        $lat = Read-Host "Latitude  (default Jerusalem 31.7683, Tel Aviv 32.0853)"
        $lon = Read-Host "Longitude (default Jerusalem 35.2137, Tel Aviv 34.7818)"
        if (-not $lat) { $lat = "31.7683" }
        if (-not $lon) { $lon = "35.2137" }
        "lat=$lat`nlon=$lon`nacc=10.0" | Set-Content -Encoding UTF8 $LocFile
        Write-Host "[OK] Saved GPS location ($lat, $lon)." -ForegroundColor Green
    }
    "4" {
        $url = "https://microg.org/fdroid/repo/com.google.android.gms-240913008.apk"
        $dst = Join-Path $DownloadsDir "microg-gmscore.apk"
        Write-Host "Opening official microG download page / fetching GmsCore..." -ForegroundColor Cyan
        try {
            Invoke-WebRequest -Uri $url -OutFile $dst -TimeoutSec 45
            Write-Host "[OK] Downloaded microG GmsCore to: $dst" -ForegroundColor Green
        } catch {
            Start-Process "https://microg.org/download.html"
        }
    }
    default { exit 0 }
}

Read-Host "`nPress Enter to close"
