$adb = "C:\Users\asus\AppData\Local\Android\Sdk\platform-tools\adb.exe"
$successCount = 0

Write-Host "Starting 10 Disconnect/Reconnect Cycles..." -ForegroundColor Cyan

for ($i = 1; $i -le 10; $i++) {
    Write-Host "Cycle ${i}: Disconnecting..."
    & $adb shell am force-stop com.windroid.remote
    Start-Sleep -Milliseconds 600
    & $adb logcat -c
    & $adb shell am start -n com.windroid.remote/.MainActivity | Out-Null
    Start-Sleep -Milliseconds 1500

    Write-Host "Cycle ${i}: Reconnecting..."
    & $adb shell input tap 293 1329
    Start-Sleep -Seconds 4

    $log = & $adb logcat -d | Select-String "WinDroidPerf" | Select-Object -Last 3
    $isConnected = $log | Select-String "state=Connected ice=CONNECTED"
    if ($isConnected) {
        Write-Host "Cycle ${i}: SUCCESS - Connected and streaming" -ForegroundColor Green
        $successCount++
    } else {
        Write-Host "Cycle ${i}: WARNING - Connection status: $log" -ForegroundColor Yellow
    }
    Start-Sleep -Milliseconds 500
}

Write-Host "Completed 10 cycles. Successful: ${successCount} / 10" -ForegroundColor Cyan
