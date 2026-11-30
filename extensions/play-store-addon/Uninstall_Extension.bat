@echo off
set "DST=%LOCALAPPDATA%\OpenGesher\extensions\play-store-addon"
if exist "%DST%" (
    rmdir /S /Q "%DST%"
    echo [OK] Removed OpenGesher Play Store Optional Extension.
) else (
    echo Extension is not currently installed.
)
pause
