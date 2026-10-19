@echo off
cd /d "%~dp0"
echo ========================================================
echo Launching WinDroid Remote Windows Host...
echo ========================================================
powershell -ExecutionPolicy Bypass -NoExit -File ".\scripts\run-host.ps1"
pause
