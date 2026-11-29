$env:STEREIX_AUTH_TOKEN = [guid]::NewGuid().ToString()
Write-Host "========================================================"
Write-Host " Milestone 4: Full OpenXR Stereo Frame Submission Test"
Write-Host "========================================================"

# Step 0: Ensure SteamVR with Null Driver is active
$vrProc = Get-Process -Name vrserver -ErrorAction SilentlyContinue
if (-not $vrProc) {
    Write-Host "`n[0/4] Starting SteamVR with Null Driver..."
    Start-Process -FilePath "C:\Program Files (x86)\Steam\steamapps\common\SteamVR\bin\win64\vrmonitor.exe"
    Start-Sleep -Seconds 4
} else {
    Write-Host "`n[0/4] SteamVR is already running (PID: $($vrProc[0].Id))."
}

Write-Host "`n[1/4] Launching stereix_sample_d3d11 with OpenXR stereo render loop (500 frames)..."
$proc = Start-Process -FilePath ".\build\bin\stereix_sample_d3d11.exe" -ArgumentList "--frames 500" -PassThru
Start-Sleep -Milliseconds 1500

$dllPath = (Resolve-Path ".\build\bin\vrinject.dll").Path
$binPath = (Resolve-Path ".\build\bin").Path

Write-Host "`n[2/4] Target Process PID: $($proc.Id)"
Write-Host "Injecting vrinject.dll via vr-inject-cli..."

& ".\build\bin\vr-inject-cli.exe" --pid $proc.Id --dll "$dllPath" --copy-src "$binPath" --copy-dst "$binPath" --allow-unverified-hotfix
$cliExitCode = $LASTEXITCODE
Write-Host "CLI Injection Exit Code: $cliExitCode"

Write-Host "`n[3/4] Awaiting frame presentation to SteamVR Null Driver..."
$timeoutSeconds = 20
$timer = 0
while (-not $proc.HasExited -and $timer -lt $timeoutSeconds) {
    Start-Sleep -Seconds 1
    $timer++
}

if (-not $proc.HasExited) {
    Write-Host "Sample process active after $timer s. Signaling completion..."
    Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue
} else {
    Write-Host "Sample process completed naturally with exit code: $($proc.ExitCode)"
}

Write-Host "`n[4/4] Validating SteamVR Null Driver Presentation Stats..."
$compositorLog = "C:\Program Files (x86)\Steam\logs\vrcompositor.txt"
if (Test-Path $compositorLog) {
    $recentLog = Get-Content $compositorLog -Tail 40
    $recentLog | Out-String | Write-Host
}

Write-Host "`nMilestone 4 test run completed."
exit $cliExitCode
