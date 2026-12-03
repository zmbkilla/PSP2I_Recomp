@echo off
rem PSP2i recomp setup: double-click, choose your ISO and the version to build; the game is built on this PC.
rem Missing build tools are downloaded into <folder>\tools (portable; deleting that folder removes them).
rem Arguments go to setup_recomp.ps1: -Iso FILE (required; asked when not given) -Target windows -Dest FOLDER -RepoUrl URL -Branch NAME
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0setup_recomp.ps1" %*
echo.
pause
