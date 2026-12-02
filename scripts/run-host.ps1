param(
    [string]$Id = "",
    [string]$Pin = "",
    [int]$Fps = 60,
    [int]$Width = 1280,
    [int]$Height = 720,
    [string]$PublicUrl = "",
    [switch]$UseTunnel
)
$ErrorActionPreference = 'Stop'
$Root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Push-Location $Root
try {
    $env:WD_STREAM_FPS = $Fps
    $env:WD_STREAM_WIDTH = $Width
    $env:WD_STREAM_HEIGHT = $Height

    if ($UseTunnel) {
        Write-Host "Starting Cloudflare Tunnel for worldwide internet connectivity..." -ForegroundColor Cyan
        $tunnelScript = Join-Path $PSScriptRoot 'manage-tunnel.ps1'
        & $tunnelScript -Action start
    }
    if ($PublicUrl) {
        $env:WD_SIGNALING_URL = $PublicUrl
    } else {
        # The Windows host is running locally, so it connects directly to local loopback 127.0.0.1:8765
        $env:WD_SIGNALING_URL = 'https://127.0.0.1:8765'
    }
    if ($Id) { 
        $env:WD_DEVICE_ID = $Id 
    } else { 
        Remove-Item env:WD_DEVICE_ID -ErrorAction SilentlyContinue 
    }
    if ($Pin) { 
        $env:WD_PIN = $Pin 
    } else { 
        Remove-Item env:WD_PIN -ErrorAction SilentlyContinue 
    }

    # Ensure signaling service is running on port 8765
    $serverScript = Join-Path $PSScriptRoot 'run-server.ps1'
    & $serverScript -Daemon

    Write-Host "Starting WinDroid Remote Host (6-Digit ID & PIN Mode)..." -ForegroundColor Cyan
    Write-Host "Signaling URL: $env:WD_SIGNALING_URL"
    Write-Host "Stream Resolution: ${Width}x${Height} @ ${Fps} FPS" -ForegroundColor Green
    & ".\out\phase3-debug\Debug\windroid-host.exe"
} finally {
    Pop-Location
}
