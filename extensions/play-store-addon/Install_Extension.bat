@echo off
set "DST=%LOCALAPPDATA%\OpenGesher\extensions\play-store-addon"
mkdir "%DST%" 2>nul
copy /Y "%~dp0extension.json" "%DST%\" >nul
copy /Y "%~dp0play_store_extension.ps1" "%DST%\" >nul
copy /Y "%~dp0Launch_Play_Store_Extension.bat" "%DST%\" >nul
echo.
echo [OK] Installed OpenGesher Play Store Optional Extension to:
echo      %DST%
echo Restart OpenGesher to see the extension button in the Dashboard.
echo.
pause
