param(
    [int]$Fps = 30,
    [int]$Width = 1280,
    [int]$Height = 720,
    [string]$SignalingUrl = $(if ($env:WD_SIGNALING_URL) { $env:WD_SIGNALING_URL } else { 'https://127.0.0.1:8765' }),
    [string]$DeviceId = $(if ($env:WD_DEVICE_ID) { $env:WD_DEVICE_ID } else { 'windows-host' }),
    [string]$Secret = $(if ($env:WD_SIGNALING_SECRET) { $env:WD_SIGNALING_SECRET } else { '508e94336700eb44f5db51af24fe517156c421e742e0e19ef4faea624ffcf977' })
)
$env:WD_STREAM_FPS = $Fps
$env:WD_STREAM_WIDTH = $Width
$env:WD_STREAM_HEIGHT = $Height
$env:WD_SIGNALING_URL = $SignalingUrl
$env:WD_DEVICE_ID = $DeviceId
$env:WD_SIGNALING_SECRET = $Secret
$env:WD_AUTO_APPROVE = '1'

$cliArgs = @(
    "--signaling-url", $SignalingUrl,
    "--device-id", $DeviceId,
    "--signaling-secret", $Secret
)

Start-Process -FilePath ".\out\phase3-debug\Debug\windroid-host.exe" -ArgumentList $cliArgs -PassThru
