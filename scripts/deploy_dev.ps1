<#
.SYNOPSIS
    Single-command local dev deploy + SHA-256 verification for Stereix Engine.
.DESCRIPTION
    Syncs Release binaries, compiled DX11/DX12/Vulkan shaders, and Layer 2 RE Engine adapter
    across launcher resources, AppData updates cache, and the target game directory,
    then verifies all SHA-256 hashes (including EXPECTED_DLL_HASH in build/expected_hash.h).
    Never modifies config.ini.
#>
[CmdletBinding()]
param(
    [string]$GameDir = 'C:\Games\Onimusha - Way of the Sword',
    [string]$ArchiveTag = '',
    [switch]$ClearLiveLog,
    [switch]$SkipGameDir
)

$ErrorActionPreference = 'Stop'
$RepoRoot = Split-Path -Parent $PSScriptRoot
Push-Location $RepoRoot

try {
    # 1. Abort if launcher/injector/target game is running (prevents locked DLLs or stale config rewrites)
    $runningNames = @('Stereix Engine', 'vr-inject-cli')
    if (-not $SkipGameDir -and (Test-Path $GameDir)) {
        $gameExes = Get-ChildItem -Path $GameDir -Filter '*.exe' -File -ErrorAction SilentlyContinue |
            Where-Object { $_.BaseName -notmatch '^(vr-inject-cli|CrashReport|unins)' } |
            Select-Object -ExpandProperty BaseName
        if ($gameExes) { $runningNames += $gameExes }
    }
    $activeProcs = Get-Process -ErrorAction SilentlyContinue | Where-Object { $runningNames -contains $_.ProcessName }
    if ($activeProcs) {
        $list = ($activeProcs | ForEach-Object { "$($_.ProcessName) (PID $($_.Id))" }) -join ', '
        throw "Active process(es) must be stopped before deploying: $list"
    }

    # 2. Verify build artifacts & EXPECTED_DLL_HASH match
    $srcDll = Join-Path $RepoRoot 'build\bin\vrinject.dll'
    $srcCli = Join-Path $RepoRoot 'build\bin\vr-inject-cli.exe'
    $srcBridge = Join-Path $RepoRoot 'build\bin\adapters\reengine\stereix_re_bridge.dll'
    $srcVriShaders = Join-Path $RepoRoot 'build\bin\vrinject_shaders'
    $srcShaders = Join-Path $RepoRoot 'build\bin\shaders'
    $expectedHashHeader = Join-Path $RepoRoot 'build\expected_hash.h'

    foreach ($req in @($srcDll, $srcCli, $srcBridge, $srcVriShaders, $expectedHashHeader)) {
        if (-not (Test-Path $req)) {
            throw "Missing required build artifact: $req. Run cmake Release build first."
        }
    }

    $hashMatch = [regex]::Match((Get-Content $expectedHashHeader -Raw), 'EXPECTED_DLL_HASH\[\]\s*=\s*L"([0-9A-Fa-f]{64})"')
    if (-not $hashMatch.Success) {
        throw "Could not parse EXPECTED_DLL_HASH from $expectedHashHeader"
    }
    $expectedDllHash = $hashMatch.Groups[1].Value.ToUpperInvariant()
    $actualDllHash = (Get-FileHash $srcDll -Algorithm SHA256).Hash.ToUpperInvariant()
    if ($actualDllHash -ne $expectedDllHash) {
        throw "Build hash drift: vrinject.dll ($actualDllHash) != build/expected_hash.h ($expectedDllHash). Rebuild vr-inject-cli!"
    }

    # 3. Optional non-destructive log archival and live log reset
    if (-not $SkipGameDir -and (Test-Path $GameDir)) {
        $storageDir = Join-Path $GameDir '_storage_'
        $vriLog = Join-Path $storageDir 'vrinject.log'
        $rootLog = Join-Path $GameDir 'vrinject.log'
        $reLog = Join-Path $GameDir 're2_framework_log.txt'

        if ($ArchiveTag) {
            if (Test-Path $vriLog) {
                $dst = Join-Path $storageDir "vrinject.$ArchiveTag.log"
                if (-not (Test-Path $dst)) { Copy-Item $vriLog $dst }
            }
            if (Test-Path $reLog) {
                $dst = Join-Path $GameDir "re2_framework_log.$ArchiveTag.txt"
                if (-not (Test-Path $dst)) { Copy-Item $reLog $dst }
            }
        }
        if ($ClearLiveLog) {
            if (Test-Path $vriLog) { Clear-Content $vriLog }
            if (Test-Path $rootLog) { Clear-Content $rootLog }
        }
    }

    # 4. Sync binaries and shaders
    $dllTargets = New-Object System.Collections.Generic.List[string]
    $cliTargets = New-Object System.Collections.Generic.List[string]
    $bridgeTargets = New-Object System.Collections.Generic.List[string]
    $vriShaderDirs = New-Object System.Collections.Generic.List[string]
    $rawShaderDirs = New-Object System.Collections.Generic.List[string]

    $resDir = Join-Path $env:LOCALAPPDATA 'Programs\launcher\resources'
    if (Test-Path $resDir) {
        $resBin = Join-Path $resDir 'bin'
        $dllTargets.Add((Join-Path $resDir 'vrinject.dll'))
        $cliTargets.Add((Join-Path $resDir 'vr-inject-cli.exe'))
        $bridgeTargets.Add((Join-Path $resDir 'adapters\reengine\stereix_re_bridge.dll'))
        $rawShaderDirs.Add((Join-Path $resDir 'shaders'))

        if (Test-Path $resBin) {
            $dllTargets.Add((Join-Path $resBin 'vrinject.dll'))
            $cliTargets.Add((Join-Path $resBin 'vr-inject-cli.exe'))
            $bridgeTargets.Add((Join-Path $resBin 'adapters\reengine\stereix_re_bridge.dll'))
            $vriShaderDirs.Add((Join-Path $resBin 'vrinject_shaders'))
        }
    }

    $updDir = Join-Path $env:APPDATA 'Stereix Engine\updates'
    if (Test-Path $updDir) {
        $vriShaderDirs.Add((Join-Path $updDir 'vrinject_shaders'))
        $rawShaderDirs.Add((Join-Path $updDir 'shaders'))
    }

    if (-not $SkipGameDir -and (Test-Path $GameDir)) {
        $dllTargets.Add((Join-Path $GameDir 'vrinject.dll'))
        $cliTargets.Add((Join-Path $GameDir 'vr-inject-cli.exe'))
        $storageDir = Join-Path $GameDir '_storage_'
        if (Test-Path $storageDir) {
            $dllTargets.Add((Join-Path $storageDir 'vrinject.dll'))
        }
        $reframeworkDir = Join-Path $GameDir 'reframework'
        if (Test-Path $reframeworkDir) {
            $bridgeTargets.Add((Join-Path $reframeworkDir 'plugins\stereix_re_bridge.dll'))
        }
        $vriShaderDirs.Add((Join-Path $GameDir 'vrinject_shaders'))
        $rawShaderDirs.Add((Join-Path $GameDir 'shaders'))
    }

    foreach ($t in $dllTargets) {
        New-Item -ItemType Directory -Force -Path (Split-Path $t) | Out-Null
        Copy-Item $srcDll $t -Force
    }
    foreach ($t in $cliTargets) {
        New-Item -ItemType Directory -Force -Path (Split-Path $t) | Out-Null
        Copy-Item $srcCli $t -Force
    }
    foreach ($t in $bridgeTargets) {
        New-Item -ItemType Directory -Force -Path (Split-Path $t) | Out-Null
        Copy-Item $srcBridge $t -Force
    }
    foreach ($sd in $vriShaderDirs) {
        New-Item -ItemType Directory -Force -Path $sd | Out-Null
        Copy-Item "$srcVriShaders\*" $sd -Recurse -Force
    }
    foreach ($sd in $rawShaderDirs) {
        New-Item -ItemType Directory -Force -Path $sd | Out-Null
        Copy-Item "$srcVriShaders\*" $sd -Recurse -Force
        if (Test-Path $srcShaders) {
            Copy-Item "$srcShaders\*" $sd -Recurse -Force
        }
    }

    # 5. Verify SHA-256 across every destination
    $srcHashes = @{
        'vrinject.dll'                    = $actualDllHash
        'vr-inject-cli.exe'               = (Get-FileHash $srcCli -Algorithm SHA256).Hash.ToUpperInvariant()
        'stereix_re_bridge.dll'           = (Get-FileHash $srcBridge -Algorithm SHA256).Hash.ToUpperInvariant()
        'osr_stereo.hlsl'                 = (Get-FileHash (Join-Path $srcVriShaders 'osr_stereo.hlsl') -Algorithm SHA256).Hash.ToUpperInvariant()
        'osr_stereo_cs_dx11.h'            = (Get-FileHash (Join-Path $srcVriShaders 'osr_stereo_cs_dx11.h') -Algorithm SHA256).Hash.ToUpperInvariant()
        'osr_stereo_cs_dx12.h'            = (Get-FileHash (Join-Path $srcVriShaders 'osr_stereo_cs_dx12.h') -Algorithm SHA256).Hash.ToUpperInvariant()
        'osr_stereo_cs_vk.h'              = (Get-FileHash (Join-Path $srcVriShaders 'osr_stereo_cs_vk.h') -Algorithm SHA256).Hash.ToUpperInvariant()
        'stereo_reprojection.hlsl'        = (Get-FileHash (Join-Path $srcVriShaders 'stereo_reprojection.hlsl') -Algorithm SHA256).Hash.ToUpperInvariant()
        'stereo_reprojection_cs_dx11.h'   = (Get-FileHash (Join-Path $srcVriShaders 'stereo_reprojection_cs_dx11.h') -Algorithm SHA256).Hash.ToUpperInvariant()
        'stereo_reprojection_cs_dx12.h'   = (Get-FileHash (Join-Path $srcVriShaders 'stereo_reprojection_cs_dx12.h') -Algorithm SHA256).Hash.ToUpperInvariant()
        'stereo_reprojection_cs_vk.h'     = (Get-FileHash (Join-Path $srcVriShaders 'stereo_reprojection_cs_vk.h') -Algorithm SHA256).Hash.ToUpperInvariant()
    }

    $checked = 0
    $mismatches = 0
    foreach ($p in $dllTargets) {
        $checked++
        if ((Get-FileHash $p -Algorithm SHA256).Hash.ToUpperInvariant() -ne $srcHashes['vrinject.dll']) {
            $mismatches++; Write-Warning "MISMATCH: $p"
        }
    }
    foreach ($p in $cliTargets) {
        $checked++
        if ((Get-FileHash $p -Algorithm SHA256).Hash.ToUpperInvariant() -ne $srcHashes['vr-inject-cli.exe']) {
            $mismatches++; Write-Warning "MISMATCH: $p"
        }
    }
    foreach ($p in $bridgeTargets) {
        $checked++
        if ((Get-FileHash $p -Algorithm SHA256).Hash.ToUpperInvariant() -ne $srcHashes['stereix_re_bridge.dll']) {
            $mismatches++; Write-Warning "MISMATCH: $p"
        }
    }
    $shaderFiles = @('osr_stereo.hlsl','osr_stereo_cs_dx11.h','osr_stereo_cs_dx12.h','osr_stereo_cs_vk.h',
                     'stereo_reprojection.hlsl','stereo_reprojection_cs_dx11.h','stereo_reprojection_cs_dx12.h','stereo_reprojection_cs_vk.h')
    foreach ($dir in ($vriShaderDirs + $rawShaderDirs)) {
        foreach ($sf in $shaderFiles) {
            $fp = Join-Path $dir $sf
            $checked++
            if (-not (Test-Path $fp) -or ((Get-FileHash $fp -Algorithm SHA256).Hash.ToUpperInvariant() -ne $srcHashes[$sf])) {
                $mismatches++; Write-Warning "MISMATCH: $fp"
            }
        }
    }

    Write-Host ("deploy_dev OK: vrinject.dll={0} vr-inject-cli={1} bridge={2}" -f $srcHashes['vrinject.dll'].Substring(0,16), $srcHashes['vr-inject-cli.exe'].Substring(0,16), $srcHashes['stereix_re_bridge.dll'].Substring(0,16))
    Write-Host ("Targets synced: dll={0} cli={1} bridge={2} shaderDirs={3} | SHA256 checked={4} mismatches={5}" -f $dllTargets.Count, $cliTargets.Count, $bridgeTargets.Count, ($vriShaderDirs.Count + $rawShaderDirs.Count), $checked, $mismatches)
    if ($mismatches -gt 0) { exit 1 }
}
finally {
    Pop-Location
}
