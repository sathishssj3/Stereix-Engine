<#
.SYNOPSIS
    Compact single-pass VR telemetry & error triage for multi-MB vrinject.log files.
.DESCRIPTION
    Summarizes [STEREO-DIAG], [PERF-DIAG], [PRE-UI-RT], [HUD-MGR-DIAG], [CAM-DIAG]/[FPV],
    and deduplicated ERROR/WARN lines in < 60 lines so agents never dump raw logs.
#>
[CmdletBinding()]
param(
    [string]$LogPath = 'C:\Games\Onimusha - Way of the Sword\_storage_\vrinject.log',
    [int]$MaxErrors = 12,
    [int]$MaxWarns = 12,
    [switch]$Redact
)

function Format-RedactedText {
    param([string]$Text)
    if (-not $Redact -or [string]::IsNullOrEmpty($Text)) { return $Text }
    $s = $Text
    $s = $s -replace 'https://(?:canary\.|ptb\.)?(?:discord(?:app)?\.com)/api/webhooks/\S+', '[REDACTED_WEBHOOK]'
    $s = $s -replace '(?i)(Bearer\s+)[A-Za-z0-9._\-+/=]+', '$1[REDACTED_TOKEN]'
    $s = $s -replace '\b(?:re|ghp|gho|ghu|ghs|sk|pk)_[A-Za-z0-9_\-]{6,}', '[REDACTED_TOKEN]'
    $s = $s -replace '[A-Za-z]:\\(?:[^\\/:*?"<>|\r\n\s''"]+\\)+([^\\/:*?"<>|\r\n\s''"]+)', '[REDACTED_PATH]\$1'
    $s = $s -replace '\\\\[^\s"''\\]+\\(?:[^\\/:*?"<>|\r\n\s''"]+\\)+([^\\/:*?"<>|\r\n\s''"]+)', '[REDACTED_UNC]\$1'
    $s = $s -replace '(?i)\bPID\s+\d+\b', 'PID [REDACTED]'
    return $s
}

$ErrorActionPreference = 'Stop'
if (-not (Test-Path $LogPath)) {
    throw "Log file not found: $LogPath"
}

$fi = Get-Item $LogPath
$totalLines = 0
$firstTs = ''
$lastTs = ''

# Config / OpenXR session lines (keep last seen concise values)
$runtimeLine = ''
$headsetLine = ''
$configLine = ''
$colorLine = ''

# [STEREO-DIAG] stats
$stereoTotal = 0
$stereoOkCount = 0
$osrExecCount = 0
$osrFlips = 0
$lastOsr = -1
$poseAgeMax = -1
$depthDims = New-Object 'System.Collections.Generic.HashSet[string]'

# [PERF-DIAG] stats
$perfCount = 0
$fpsSum = 0.0; $fpsMin = 999999.0; $fpsMax = 0.0
$frameMsSum = 0.0; $frameMsMax = 0.0
$dropMax = 0; $dropEvents = 0; $lastDrop = -1; $dropDeltaSum = 0
$vramUseMin = 999999; $vramUseMax = 0; $vramBudMin = 999999; $vramBudMax = 0

# UI / HUD / OSR-VRAM flip tracking
$preUiTotal = 0; $preUiFlips = 0; $lastPreUi = -1
$hudDiagTotal = 0; $hudClrFlips = 0; $lastClrUi = -1
$hudContexts = New-Object 'System.Collections.Generic.HashSet[string]'
$osrVramEvents = New-Object 'System.Collections.Generic.List[string]'
$camNotes = New-Object 'System.Collections.Generic.List[string]'
$supervisorNotes = New-Object 'System.Collections.Generic.List[string]'

# Deduplicated errors & warnings
$errorCounts = @{}
$warnCounts = @{}

$rxTs = [regex]'^\[?(\d{4}-\d{2}-\d{2}[ T]\d{2}:\d{2}:\d{2}|\d{2}:\d{2}:\d{2}(?:\.\d+)?)'
$rxStereoOk = [regex]'finalStereo=(\d)'
$rxOsr = [regex]'osrExec=(\d)'
$rxDepth = [regex]'depth=(\d+x\d+|none|null)'
$rxPoseAgeMax = [regex]'poseAge=\([^)]*max=(\d+)'
$rxPerfStereoOk = [regex]'stereoOk=([0-9]+(?:\.[0-9]+)?)%'
$rxFps = [regex]'fps=([0-9]+(?:\.[0-9]+)?)'
$rxFrameMs = [regex]'frameMs=\(avg=([0-9]+(?:\.[0-9]+)?)[^)]*max=([0-9]+(?:\.[0-9]+)?)'
$rxDrop = [regex]'drop=(\d+)'
$rxVram = [regex]'vram=(\d+)/(\d+)'
$rxPreUi = [regex]'active=(\d)'
$rxHudClr = [regex]'clrUi=(\d)'
$rxHudCtx = [regex]'ctx=([A-Za-z0-9_]+)'

foreach ($line in [System.IO.File]::ReadLines($LogPath)) {
    $totalLines++
    $mTs = $rxTs.Match($line)
    if ($mTs.Success) {
        if (-not $firstTs) { $firstTs = $mTs.Groups[1].Value }
        $lastTs = $mTs.Groups[1].Value
    }

    if ($line -match 'OpenXR: Active Runtime =|XrSystemProperties|ViewConfig') {
        $runtimeLine = $line.Trim()
    }
    if ($line -match 'HMD=|RecommendedEye=|\bxrGetSystem succeeded\b|LocateViews #1\b') {
        $headsetLine = $line.Trim()
    }
    if ($line -match 'Convergence=|Config loaded|srgbCorrection') {
        $configLine = $line.Trim()
    }
    if ($line -match '\[COLOR-DIAG\]') {
        $colorLine = $line.Trim()
    }
    if ($line -match '\[OSR-VRAM\]') {
        if ($osrVramEvents.Count -lt 8) { $osrVramEvents.Add($line.Trim()) }
    }

    if ($line -match '\[STEREO-DIAG\]') {
        $stereoTotal++
        $mOk = $rxStereoOk.Match($line)
        if ($mOk.Success -and $mOk.Groups[1].Value -eq '1') { $stereoOkCount++ }
        $mO = $rxOsr.Match($line)
        if ($mO.Success) {
            $cur = [int]$mO.Groups[1].Value
            if ($cur -eq 1) { $osrExecCount++ }
            if ($lastOsr -ge 0 -and $cur -ne $lastOsr) { $osrFlips++ }
            $lastOsr = $cur
        }
        $mD = $rxDepth.Match($line)
        if ($mD.Success) { [void]$depthDims.Add($mD.Groups[1].Value) }
        continue
    }

    if ($line -match '\[PERF-DIAG\]') {
        $perfCount++
        $mP = $rxPoseAgeMax.Match($line)
        if ($mP.Success) {
            $pa = [int]$mP.Groups[1].Value
            if ($pa -gt $poseAgeMax) { $poseAgeMax = $pa }
        }
        $mF = $rxFps.Match($line)
        if ($mF.Success) {
            $f = [double]$mF.Groups[1].Value
            $fpsSum += $f
            if ($f -lt $fpsMin) { $fpsMin = $f }
            if ($f -gt $fpsMax) { $fpsMax = $f }
        }
        $mMs = $rxFrameMs.Match($line)
        if ($mMs.Success) {
            $msAvgSample = [double]$mMs.Groups[1].Value
            $msMaxSample = [double]$mMs.Groups[2].Value
            $frameMsSum += $msAvgSample
            if ($msMaxSample -gt $frameMsMax) { $frameMsMax = $msMaxSample }
        }
        $mDr = $rxDrop.Match($line)
        if ($mDr.Success) {
            $dr = [int]$mDr.Groups[1].Value
            if ($dr -gt 0) { $dropEvents++ }
            if ($dr -gt $dropMax) { $dropMax = $dr }
            if ($lastDrop -ge 0 -and $dr -gt $lastDrop) { $dropDeltaSum += ($dr - $lastDrop) }
            elseif ($lastDrop -lt 0) { $dropDeltaSum += $dr }
            $lastDrop = $dr
        }
        $mV = $rxVram.Match($line)
        if ($mV.Success) {
            $u = [int]$mV.Groups[1].Value
            $b = [int]$mV.Groups[2].Value
            if ($u -lt $vramUseMin) { $vramUseMin = $u }
            if ($u -gt $vramUseMax) { $vramUseMax = $u }
            if ($b -lt $vramBudMin) { $vramBudMin = $b }
            if ($b -gt $vramBudMax) { $vramBudMax = $b }
        }
        continue
    }

    if ($line -match '\[PRE-UI-RT\]') {
        $preUiTotal++
        $mPu = $rxPreUi.Match($line)
        if ($mPu.Success) {
            $cur = [int]$mPu.Groups[1].Value
            if ($lastPreUi -ge 0 -and $cur -ne $lastPreUi) { $preUiFlips++ }
            $lastPreUi = $cur
        }
        continue
    }

    if ($line -match '\[HUD-MGR-DIAG\]') {
        $hudDiagTotal++
        $mHc = $rxHudClr.Match($line)
        if ($mHc.Success) {
            $cur = [int]$mHc.Groups[1].Value
            if ($lastClrUi -ge 0 -and $cur -ne $lastClrUi) { $hudClrFlips++ }
            $lastClrUi = $cur
        }
        $mCtx = $rxHudCtx.Match($line)
        if ($mCtx.Success) { [void]$hudContexts.Add($mCtx.Groups[1].Value) }
        continue
    }

    if ($line -match '\[Supervisor\]|\[FlightRecorder\]') {
        if ($supervisorNotes.Count -lt 8) { $supervisorNotes.Add($line.Trim()) }
    }

    if ($line -match '\[CAM-DIAG\]|\[FPV\]') {
        if ($camNotes.Count -lt 5) { $camNotes.Add($line.Trim()) }
        elseif ($line -match 'mode|Scene|Fail|Timeout|Re-enable|Connected') {
            if ($camNotes.Count -lt 8) { $camNotes.Add($line.Trim()) }
        }
        continue
    }

    if ($line -match '\[ERROR\]|\bERROR\b') {
        $sig = ($line -replace '^\[?[^\]]+\]?\s*', '') -replace '0x[0-9A-Fa-f]+', '0xHEX' -replace '\b\d+\b', 'N'
        if ($sig.Length -gt 120) { $sig = $sig.Substring(0, 120) + '...' }
        $errorCounts[$sig] = ($errorCounts[$sig] -as [int]) + 1
        continue
    }

    if ($line -match '\[WARN\]|\bWARN\b') {
        $sig = ($line -replace '^\[?[^\]]+\]?\s*', '') -replace '0x[0-9A-Fa-f]+', '0xHEX' -replace '\b\d+\b', 'N'
        if ($sig.Length -gt 120) { $sig = $sig.Substring(0, 120) + '...' }
        $warnCounts[$sig] = ($warnCounts[$sig] -as [int]) + 1
    }
}

$sizeKB = [math]::Round($fi.Length / 1KB, 1)
Write-Host (Format-RedactedText ("=== VR Log Summary: {0} ({1} KB, {2} lines) ===" -f $fi.Name, $sizeKB, $totalLines))
if ($firstTs -or $lastTs) { Write-Host ("Window: {0} -> {1}" -f $firstTs, $lastTs) }
if ($runtimeLine) { Write-Host (Format-RedactedText ("Runtime: {0}" -f $runtimeLine)) }
if ($headsetLine) { Write-Host (Format-RedactedText ("Headset: {0}" -f $headsetLine)) }
if ($configLine)  { Write-Host (Format-RedactedText ("Config:  {0}" -f $configLine)) }
if ($colorLine)   { Write-Host (Format-RedactedText ("Color:   {0}" -f $colorLine)) }

if ($stereoTotal -gt 0) {
    $stPct = [math]::Round(100.0 * $stereoOkCount / $stereoTotal, 1)
    $osrPct = [math]::Round(100.0 * $osrExecCount / $stereoTotal, 1)
    $dList = if ($depthDims.Count -gt 0) { ($depthDims -join ', ') } else { 'none' }
    Write-Host ("STEREO-DIAG (n={0}): stereoOk={1}% | osrExec={2}% (flips={3}) | poseAgeMax={4} | depth=[{5}]" -f $stereoTotal, $stPct, $osrPct, $osrFlips, $poseAgeMax, $dList)
} else {
    Write-Host 'STEREO-DIAG: none'
}

if ($perfCount -gt 0) {
    $fpsAvg = [math]::Round($fpsSum / $perfCount, 1)
    $msAvg = [math]::Round($frameMsSum / $perfCount, 1)
    $vStr = if ($vramUseMax -gt 0) { "$vramUseMin..$vramUseMax / $vramBudMin..$vramBudMax MB" } else { 'n/a' }
    Write-Host ("PERF-DIAG   (n={0}): fps avg={1} (min={2} max={3}) | frameMs avg={4} max={5} | drop(nonZeroWin={6} max={7}) | vram={8}" -f $perfCount, $fpsAvg, [math]::Round($fpsMin,1), [math]::Round($fpsMax,1), $msAvg, [math]::Round($frameMsMax,1), $dropEvents, $dropMax, $vStr)
} else {
    Write-Host 'PERF-DIAG: none'
}

Write-Host ("UI/HUD Stability: PRE-UI-RT logs={0} (flips={1}) | HUD-MGR logs={2} (clrUiFlips={3}) | ctx=[{4}]" -f $preUiTotal, $preUiFlips, $hudDiagTotal, $hudClrFlips, ($hudContexts -join ', '))
if ($osrVramEvents.Count -gt 0) {
    Write-Host "OSR-VRAM transitions:"
    foreach ($e in $osrVramEvents) { Write-Host "  $e" }
}
if ($camNotes.Count -gt 0) {
    Write-Host "CAM/FPV highlights:"
    foreach ($c in $camNotes) { Write-Host ("  " + (Format-RedactedText $c)) }
}
if ($supervisorNotes.Count -gt 0) {
    Write-Host "Supervisor/FlightRecorder highlights:"
    foreach ($s in $supervisorNotes) { Write-Host ("  " + (Format-RedactedText $s)) }
}

if ($errorCounts.Count -gt 0) {
    Write-Host "Top ERROR signatures:"
    $errorCounts.GetEnumerator() | Sort-Object Value -Descending | Select-Object -First $MaxErrors | ForEach-Object {
        Write-Host ("  [{0}x] {1}" -f $_.Value, $_.Key)
    }
} else {
    Write-Host 'Errors: 0'
}

if ($warnCounts.Count -gt 0) {
    Write-Host "Top WARN signatures:"
    $warnCounts.GetEnumerator() | Sort-Object Value -Descending | Select-Object -First $MaxWarns | ForEach-Object {
        Write-Host ("  [{0}x] {1}" -f $_.Value, $_.Key)
    }
} else {
    Write-Host 'Warnings: 0'
}
