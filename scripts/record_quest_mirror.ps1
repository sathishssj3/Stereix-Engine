<#
.SYNOPSIS
    Records a hardware-encoded (NVENC H.264) 16:9 video of your Meta Quest 2 view
    from the laptop using OculusMirror.exe + ffmpeg, with optional game audio.
.DESCRIPTION
    Use this script when you want a widescreen 16:9 showcase video WITH desktop audio
    from your laptop while wearing the Meta Quest 2.
    For zero-setup uncompressed eye recording right inside VR (no extra window),
    just press Ctrl+F11 in-game!
.PARAMETER DurationSec
    Optional auto-stop duration in seconds (0 = press 'q' in this window to stop).
.PARAMETER OutputDir
    Directory where the MP4 file will be saved (default: debug_dumps in Onimusha _storage_ or repo videos/).
.PARAMETER Width
    Mirror window width in pixels (default: 1280).
.PARAMETER Height
    Mirror window height in pixels (default: 720).
.PARAMETER Fps
    Target framerate (default: 60).
.PARAMETER NoAudio
    Skip desktop audio recording.
#>
param(
    [int]$DurationSec = 0,
    [string]$OutputDir = "",
    [int]$Width = 1280,
    [int]$Height = 720,
    [int]$Fps = 60,
    [switch]$NoAudio
)

$ErrorActionPreference = 'Stop'

$mirrorExe = 'C:\Program Files\Meta Horizon\Support\oculus-diagnostics\OculusMirror.exe'
if (-not (Test-Path -LiteralPath $mirrorExe)) {
    throw "OculusMirror.exe not found at $mirrorExe. Use Ctrl+F11 in-game for built-in VR video capture."
}

$ffmpeg = Get-Command ffmpeg -ErrorAction SilentlyContinue
if (-not $ffmpeg) {
    throw "ffmpeg not found on PATH. Use Ctrl+F11 in-game for built-in VR video capture."
}

if ([string]::IsNullOrWhiteSpace($OutputDir)) {
    $gameDumpDir = 'C:\Games\Onimusha - Way of the Sword\_storage_\debug_dumps'
    if (Test-Path -LiteralPath (Split-Path -Parent $gameDumpDir)) {
        $OutputDir = $gameDumpDir
    } else {
        $OutputDir = Join-Path (Get-Location) 'videos'
    }
}
New-Item -ItemType Directory -Force -Path $OutputDir | Out-Null

$stamp = Get-Date -Format 'yyyyMMdd_HHmmss'
$outFile = Join-Path $OutputDir "quest_mirror_$stamp.mp4"

# Launch OculusMirror cleanly (LeftEye, cropped 16:9, stabilized FOV) if not already open
$mirrorProc = Get-Process -Name 'OculusMirror' -ErrorAction SilentlyContinue | Select-Object -First 1
$startedMirror = $false
if (-not $mirrorProc) {
    Write-Host "Launching OculusMirror (${Width}x${Height}, LeftEye, Rectilinear)..."
    $mirrorProc = Start-Process -FilePath $mirrorExe -ArgumentList @(
        '--Size', $Width, $Height,
        '--LeftEyeOnly',
        '--DisableTimewarp',
        '--FovTanAngleMultiplier', '1.0', '1.0'
    ) -PassThru
    $startedMirror = $true
    Start-Sleep -Seconds 2
}

$ffArgs = @(
    '-y',
    '-f', 'gdigrab',
    '-framerate', "$Fps",
    '-draw_mouse', '0',
    '-i', 'title=Oculus Mirror'
)

if (-not $NoAudio) {
    # Try WASAPI/dshow loopback only if user explicitly configured Stereo Mix / virtual cable;
    # fall back seamlessly to video-only if no loopback device is listed.
    $dshowList = & $ffmpeg.Source -list_devices true -f dshow -i dummy 2>&1 | Out-String
    if ($dshowList -match '"([^"]*(?:Stereo Mix|Loopback|Virtual Audio|Oculus Virtual Audio)[^"]*)"') {
        $audioDev = $Matches[1]
        Write-Host "Capturing audio from: $audioDev"
        $ffArgs += @('-f', 'dshow', '-i', "audio=$audioDev", '-c:a', 'aac', '-b:a', '192k')
    } else {
        Write-Host "No loopback audio device detected (recording clean video only; enable Stereo Mix to include sound)."
    }
}

if ($DurationSec -gt 0) {
    $ffArgs += @('-t', "$DurationSec")
}

# Prefer RTX NVENC hardware H.264 encoder for near-zero VR performance impact
$encoders = & $ffmpeg.Source -hide_banner -encoders 2>&1 | Out-String
if ($encoders -match 'h264_nvenc') {
    $ffArgs += @('-c:v', 'h264_nvenc', '-preset', 'p4', '-rc', 'vbr', '-cq', '19', '-b:v', '14M', '-maxrate', '20M', '-pix_fmt', 'yuv420p')
} else {
    $ffArgs += @('-c:v', 'libx264', '-preset', 'veryfast', '-crf', '18', '-pix_fmt', 'yuv420p')
}

$ffArgs += @('-movflags', '+faststart', $outFile)

Write-Host ""
Write-Host "Recording Quest 2 mirror -> $outFile"
if ($DurationSec -gt 0) {
    Write-Host "Auto-stopping in $DurationSec seconds..."
} else {
    Write-Host "Press 'q' in this window to stop and save the video."
}
Write-Host ""

try {
    & $ffmpeg.Source @ffArgs
} finally {
    if ($startedMirror -and $mirrorProc -and -not $mirrorProc.HasExited) {
        Stop-Process -Id $mirrorProc.Id -ErrorAction SilentlyContinue
    }
}

if (Test-Path -LiteralPath $outFile) {
    $sizeMb = [Math]::Round((Get-Item -LiteralPath $outFile).Length / 1MB, 2)
    Write-Host "Saved Quest 2 video: $outFile ($sizeMb MB)"
}
