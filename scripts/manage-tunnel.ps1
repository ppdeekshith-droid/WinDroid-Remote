param(
    [ValidateSet("start", "stop", "status", "restart")]
    [string]$Action = "start",
    [int]$Port = 8765,
    [string]$Protocol = "https",
    [int]$MetricsPort = 20241,
    [int]$TimeoutSeconds = 25
)

$ErrorActionPreference = "Stop"
$ProjectRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$ToolsDir = Join-Path $ProjectRoot "tools"
$OutDir = Join-Path $ProjectRoot "out"
$LogFile = Join-Path $OutDir "cloudflared.log"
$InfoFile = Join-Path $OutDir "tunnel_info.json"
$UrlFile = Join-Path $OutDir "tunnel_url.txt"

if (-not (Test-Path $OutDir)) {
    New-Item -ItemType Directory -Path $OutDir -Force | Out-Null
}

function Find-Cloudflared {
    $cmd = Get-Command cloudflared -ErrorAction SilentlyContinue
    if ($cmd) {
        return $cmd.Source
    }
    $localTool = Join-Path $ToolsDir "cloudflared.exe"
    if (Test-Path $localTool) {
        return $localTool
    }
    # Standard program files installations
    $prog64 = "C:\Program Files\cloudflared\cloudflared.exe"
    if (Test-Path $prog64) { return $prog64 }
    $prog32 = "C:\Program Files (x86)\cloudflared\cloudflared.exe"
    if (Test-Path $prog32) { return $prog32 }

    # If missing, download portable binary
    Write-Host "cloudflared not found. Downloading portable binary to $localTool..." -ForegroundColor Yellow
    if (-not (Test-Path $ToolsDir)) {
        New-Item -ItemType Directory -Path $ToolsDir -Force | Out-Null
    }
    $url = "https://github.com/cloudflare/cloudflared/releases/latest/download/cloudflared-windows-amd64.exe"
    curl.exe -L $url -o $localTool
    if (-not (Test-Path $localTool)) {
        throw "Failed to download cloudflared to $localTool"
    }
    return $localTool
}

function Stop-TunnelInternal {
    $stopped = $false
    if (Test-Path $InfoFile) {
        try {
            $info = Get-Content $InfoFile -Raw | ConvertFrom-Json
            if ($info.PID) {
                $proc = Get-Process -Id $info.PID -ErrorAction SilentlyContinue
                if ($proc) {
                    Write-Host "Stopping cloudflared process (PID $($info.PID))..." -ForegroundColor Cyan
                    Stop-Process -Id $info.PID -Force -ErrorAction SilentlyContinue
                    $stopped = $true
                }
            }
        } catch {
            # ignore parse errors
        }
        Remove-Item $InfoFile -Force -ErrorAction SilentlyContinue
    }
    Remove-Item $UrlFile -Force -ErrorAction SilentlyContinue

    # Cleanup any stray cloudflared processes running trycloudflare tunnels
    $strays = Get-Process cloudflared -ErrorAction SilentlyContinue
    if ($strays) {
        foreach ($p in $strays) {
            Write-Host "Stopping stray cloudflared (PID $($p.Id))..." -ForegroundColor DarkGray
            Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue
            $stopped = $true
        }
    }
    return $stopped
}

function Get-TunnelStatus {
    if (Test-Path $InfoFile) {
        try {
            $info = Get-Content $InfoFile -Raw | ConvertFrom-Json
            if ($info.PID) {
                $proc = Get-Process -Id $info.PID -ErrorAction SilentlyContinue
                if ($proc) {
                    Write-Host "=== Cloudflare Tunnel Status ===" -ForegroundColor Green
                    Write-Host "Status:        RUNNING" -ForegroundColor Green
                    Write-Host "PID:           $($info.PID)"
                    Write-Host "Public URL:    $($info.PublicUrl)" -ForegroundColor Yellow
                    Write-Host "Target:        $($info.Target)"
                    Write-Host "Started:       $($info.StartedAt)"
                    return $info
                }
            }
        } catch {}
    }
    Write-Host "=== Cloudflare Tunnel Status ===" -ForegroundColor Yellow
    Write-Host "Status: NOT RUNNING" -ForegroundColor Red
    return $null
}

if ($Action -eq "stop") {
    $wasRunning = Stop-TunnelInternal
    if ($wasRunning) {
        Write-Host "Tunnel stopped successfully." -ForegroundColor Green
    } else {
        Write-Host "Tunnel was not running." -ForegroundColor Yellow
    }
    exit 0
}

if ($Action -eq "status") {
    Get-TunnelStatus | Out-Null
    exit 0
}

if ($Action -eq "restart") {
    Stop-TunnelInternal | Out-Null
    Start-Sleep -Seconds 1
}

if ($Action -in @("start", "restart")) {
    # Check if already running
    $existing = Get-TunnelStatus
    if ($existing) {
        Write-Host "Tunnel is already active at: $($existing.PublicUrl)" -ForegroundColor Green
        exit 0
    }

    $bin = Find-Cloudflared
    Write-Host "Using cloudflared binary: $bin" -ForegroundColor DarkCyan

    $targetUrl = if ($Protocol -eq "https") { "https://localhost:$Port" } else { "http://localhost:$Port" }
    $tlsArg = if ($Protocol -eq "https") { "--no-tls-verify" } else { "" }

    if (Test-Path $LogFile) {
        Remove-Item $LogFile -Force -ErrorAction SilentlyContinue
    }

    $argsList = "tunnel --url $targetUrl $tlsArg --metrics localhost:$MetricsPort --logfile `"$LogFile`""
    Write-Host "Starting tunnel to $targetUrl..." -ForegroundColor Cyan

    $cmdLine = "`"$bin`" $argsList"
    $res = Invoke-CimMethod -ClassName Win32_Process -MethodName Create -Arguments @{ CommandLine = $cmdLine }
    if ($res.ReturnValue -ne 0 -or -not $res.ProcessId) {
        throw "Failed to start cloudflared process (ReturnValue: $($res.ReturnValue))."
    }

    $pidNum = $res.ProcessId
    Write-Host "Waiting for tunnel assignment from Cloudflare (timeout: ${TimeoutSeconds}s)..." -ForegroundColor Yellow

    $publicUrl = $null
    $elapsed = 0
    $regex = 'https://[a-zA-Z0-9-]+\.trycloudflare\.com'

    while ($elapsed -lt $TimeoutSeconds) {
        Start-Sleep -Seconds 1
        $elapsed++

        $proc = Get-Process -Id $pidNum -ErrorAction SilentlyContinue
        if (-not $proc) {
            $errContent = if (Test-Path $LogFile) { Get-Content $LogFile -Raw } else { "" }
            throw "cloudflared process terminated unexpectedly. Log:`n$errContent"
        }

        if (Test-Path $LogFile) {
            $content = Get-Content $LogFile -Raw -ErrorAction SilentlyContinue
            if ($content -match $regex) {
                $publicUrl = $matches[0]
                break
            }
        }
    }

    if (-not $publicUrl) {
        Stop-Process -Id $pidNum -Force -ErrorAction SilentlyContinue
        throw "Failed to obtain public URL from cloudflared within ${TimeoutSeconds}s. Check $LogFile."
    }

    $info = [PSCustomObject]@{
        PID = $pidNum
        PublicUrl = $publicUrl
        Target = $targetUrl
        StartedAt = (Get-Date).ToString("yyyy-MM-ddTHH:mm:ssK")
    }

    $info | ConvertTo-Json | Set-Content -Path $InfoFile -Force
    $publicUrl | Set-Content -Path $UrlFile -Force

    Write-Host "`n========================================================" -ForegroundColor Green
    Write-Host "  WORLDWIDE PUBLIC SIGNALING TUNNEL ACTIVE" -ForegroundColor Green
    Write-Host "========================================================" -ForegroundColor Green
    Write-Host "Public Signaling URL: " -NoNewline
    Write-Host $publicUrl -ForegroundColor Yellow -BackgroundColor Black
    Write-Host "`nUse this URL on Android device over 4G/5G/Remote Wi-Fi!"
    Write-Host "Tunnel Process PID:   $pidNum"
    Write-Host "To stop tunnel:       .\scripts\manage-tunnel.ps1 -Action stop"
    Write-Host "========================================================`n" -ForegroundColor Green
}
