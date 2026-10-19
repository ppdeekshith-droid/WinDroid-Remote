$ErrorActionPreference = 'Stop'
Push-Location (Join-Path $PSScriptRoot '..')
try {
    if (-not $env:WD_SIGNALING_URL) { $env:WD_SIGNALING_URL = 'https://192.168.31.99:8765' }
    if (-not $env:WD_DEVICE_ID) { $env:WD_DEVICE_ID = 'windows-host' }
    if (-not $env:WD_SIGNALING_SECRET) {
        Write-Host "Warning: WD_SIGNALING_SECRET environment variable not set. Please set it before running." -ForegroundColor Yellow
    }
    Write-Host "Starting WinDroid Remote Host..." -ForegroundColor Cyan
    Write-Host "Signaling URL: $env:WD_SIGNALING_URL"
    Write-Host "Device ID: $env:WD_DEVICE_ID"
    Start-Process -FilePath ".\out\phase3-debug\Debug\windroid-host.exe" -Wait
} finally {
    Pop-Location
}
