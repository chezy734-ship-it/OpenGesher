@echo off
set "DST=%LOCALAPPDATA%\ShvungUp\extensions\microg-addon"
if exist "%DST%" (
    rmdir /S /Q "%DST%"
    echo [OK] Removed ShvungUp microG Configuration Extension.
) else (
    echo Extension is not currently installed.
)
pause
