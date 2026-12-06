@echo off
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0setup_recomp.ps1" %*
echo.
pause
