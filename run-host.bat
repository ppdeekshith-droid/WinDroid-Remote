@echo off
cd /d "%~dp0"
echo ========================================================
echo Launching WinDroid Remote Windows Host...
echo ========================================================
powershell -ExecutionPolicy Bypass -File ".\scripts\run-host.ps1" -UseTunnel
pause
