@echo off
set "DST=%LOCALAPPDATA%\ShvungUp\extensions\microg-addon"
mkdir "%DST%" 2>nul
copy /Y "%~dp0extension.json" "%DST%\" >nul
copy /Y "%~dp0microg_manager.ps1" "%DST%\" >nul
copy /Y "%~dp0Launch_MicroG_Manager.bat" "%DST%\" >nul
echo.
echo [OK] Installed ShvungUp microG Configuration Extension to:
echo      %DST%
echo Restart ShvungUp to manage Google Account & GPS from the Dashboard.
echo.
pause
