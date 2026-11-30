@echo off
set "DST=%LOCALAPPDATA%\ShvungUp\extensions\play-store-addon"
if exist "%DST%" (
    rmdir /S /Q "%DST%"
    echo [OK] Removed ShvungUp Play Store Optional Extension.
) else (
    echo Extension is not currently installed.
)
pause
