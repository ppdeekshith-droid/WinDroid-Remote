param(
    [switch]$Daemon
)
$ErrorActionPreference = 'Stop'
$Root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Push-Location $Root
try {
    if (-not $env:WD_SIGNALING_SECRET) {
        $env:WD_SIGNALING_SECRET = '508e94336700eb44f5db51af24fe517156c421e742e0e19ef4faea624ffcf977'
    }
    $keyFile = 'C:\Users\asus\.windroid_tls\server-key.pem'
    $certFile = 'C:\Users\asus\.windroid_tls\server-fullchain.pem'
    if (-not (Test-Path $keyFile)) { $keyFile = Join-Path $Root 'tls\server-key.pem' }
    if (-not (Test-Path $certFile)) { $certFile = Join-Path $Root 'tls\server-cert.pem' }
    if (-not (Test-Path $keyFile) -or -not (Test-Path $certFile)) {
        throw "TLS certificate or key not found. Expected at C:\Users\asus\.windroid_tls\ or .\tls\"
    }
    $pythonExe = Join-Path $Root '.venv\Scripts\python.exe'

    # Check if already listening on port 8765
    $isListening = $false
    try {
        $client = [System.Net.Sockets.TcpClient]::new()
        $res = $client.BeginConnect("127.0.0.1", 8765, $null, $null)
        if ($res.AsyncWaitHandle.WaitOne(400, $false)) {
            $client.EndConnect($res)
            $isListening = $client.Connected
        }
        $client.Close()
    } catch {}

    if ($isListening) {
        Write-Host "WinDroid Signaling Service is already active on port 8765." -ForegroundColor Green
        return
    }

    if ($Daemon) {
        Write-Host "Starting WinDroid TLS Signaling Service as detached background daemon..." -ForegroundColor Cyan
        $cmdLine = "`"$pythonExe`" -m uvicorn app.main:app --app-dir `"$Root\server`" --host 0.0.0.0 --port 8765 --ssl-keyfile `"$keyFile`" --ssl-certfile `"$certFile`""
        $res = Invoke-CimMethod -ClassName Win32_Process -MethodName Create -Arguments @{ CommandLine = $cmdLine; CurrentDirectory = $Root }
        if ($res.ReturnValue -ne 0) {
            throw "Failed to start signaling server (ReturnValue: $($res.ReturnValue))"
        }

        # Wait for port 8765 to respond
        $ready = $false
        for ($i = 0; $i -lt 15; $i++) {
            Start-Sleep -Milliseconds 400
            try {
                $check = [System.Net.Sockets.TcpClient]::new()
                $ar = $check.BeginConnect("127.0.0.1", 8765, $null, $null)
                if ($ar.AsyncWaitHandle.WaitOne(300, $false)) {
                    $check.EndConnect($ar)
                    $ready = $check.Connected
                }
                $check.Close()
                if ($ready) { break }
            } catch {}
        }
        if ($ready) {
            Write-Host "WinDroid Signaling Service successfully started on port 8765." -ForegroundColor Green
        } else {
            Write-Warning "Signaling Service started (PID $($res.ProcessId)), but port 8765 not responding yet."
        }
    } else {
        Write-Host "Starting WinDroid TLS Signaling Service in foreground..." -ForegroundColor Cyan
        Write-Host "Cert: $certFile"
        Write-Host "Key:  $keyFile"
        & $pythonExe -m uvicorn app.main:app --app-dir server --host 0.0.0.0 --port 8765 --ssl-keyfile $keyFile --ssl-certfile $certFile
    }
} finally {
    Pop-Location
}
