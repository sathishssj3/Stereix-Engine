$ErrorActionPreference = "Stop"

# Resolve repo root whether invoked from root or scripts/
$repoRoot = Split-Path -Parent $PSScriptRoot
if (-not (Test-Path (Join-Path $repoRoot "stereix-client"))) {
    $repoRoot = (Get-Location).Path
}

$failed = $false

# 1. Ban All-Rights-Reserved & GPL-3.0 upstream repo slugs in source, CMake, and manifests
# (Runtime conflict DLL names like UEVRBackend.dll in policy/refusal code are intentionally allowed.)
$bannedRepoSlugs = @(
    'praydog/UEVR',
    'SpecialKO/SpecialK',
    'tig3rmast3r/OFXR-Bridge',
    'Raicuparta/uuvr',
    'EncidXVII/PortXR',
    'matzman666/OpenVR-InputEmulator',
    'maximegmd/CyberEngineTweaks',
    'WolvenKit/WolvenKit'
)

$slugScanPaths = @(
    (Join-Path $repoRoot "stereix-client/cmake"),
    (Join-Path $repoRoot "stereix-client/CMakeLists.txt"),
    (Join-Path $repoRoot "stereix-client/src"),
    (Join-Path $repoRoot "stereix-client/include"),
    (Join-Path $repoRoot "stereix-client/adapters"),
    (Join-Path $repoRoot "stereix-client/launcher/package.json"),
    (Join-Path $repoRoot "stereix-backend/package.json")
)

$slugHits = @()
foreach ($targetPath in $slugScanPaths) {
    if (-not (Test-Path -LiteralPath $targetPath)) { continue }
    $item = Get-Item -LiteralPath $targetPath
    $files = if ($item.PSIsContainer) {
        Get-ChildItem -LiteralPath $targetPath -Recurse -File -ErrorAction SilentlyContinue | Where-Object {
            $_.FullName -notmatch '([\\/]rendering[\\/](vulkan|openxr)[\\/]|[\\/]node_modules[\\/])'
        }
    } else {
        @($item)
    }
    foreach ($f in $files) {
        $matches = Select-String -LiteralPath $f.FullName -Pattern $bannedRepoSlugs -SimpleMatch -ErrorAction SilentlyContinue
        foreach ($m in $matches) {
            $slugHits += "$($f.FullName):$($m.LineNumber): $($m.Line.Trim())"
        }
    }
}

if ($slugHits.Count -gt 0) {
    Write-Host "FAIL: Banned GPL/All-Rights-Reserved repository reference found:" -ForegroundColor Red
    $slugHits | ForEach-Object { Write-Host "  $_" -ForegroundColor Red }
    $failed = $true
} else {
    Write-Host "PASS: License firewall upstream slug check (0 hits across CMake/src/adapters/manifests)" -ForegroundColor Green
}

# 2. Scan STEREIX-authored source files for GPL license headers (skip vendored SDK headers)
$gplScanDirs = @(
    (Join-Path $repoRoot "stereix-client/src"),
    (Join-Path $repoRoot "stereix-client/include"),
    (Join-Path $repoRoot "stereix-client/adapters"),
    (Join-Path $repoRoot "stereix-client/launcher/electron")
)

$codeExtensions = @('.h', '.hpp', '.c', '.cpp', '.hlsl', '.ts', '.tsx', '.js', '.mjs')
$gplHits = @()
foreach ($dir in $gplScanDirs) {
    if (-not (Test-Path -LiteralPath $dir)) { continue }
    $files = Get-ChildItem -LiteralPath $dir -Recurse -File -ErrorAction SilentlyContinue | Where-Object {
        ($codeExtensions -contains $_.Extension.ToLowerInvariant()) -and
        ($_.FullName -notmatch '([\\/]rendering[\\/](vulkan|openxr)[\\/]|[\\/]third_party[\\/]|[\\/]node_modules[\\/])')
    }
    foreach ($f in $files) {
        $matches = Select-String -LiteralPath $f.FullName -Pattern 'GNU General Public License' -SimpleMatch -ErrorAction SilentlyContinue
        foreach ($m in $matches) {
            $gplHits += "$($f.FullName):$($m.LineNumber): $($m.Line.Trim())"
        }
    }
}

if ($gplHits.Count -gt 0) {
    Write-Host "FAIL: GPL license notice detected in STEREIX source:" -ForegroundColor Red
    $gplHits | ForEach-Object { Write-Host "  $_" -ForegroundColor Red }
    $failed = $true
} else {
    Write-Host "PASS: Zero GPL license headers in STEREIX source trees" -ForegroundColor Green
}

# 3. Validate JSON syntax across all Layer 3 profiles
$profilesDir = Join-Path $repoRoot "stereix-client/profiles"
if (-not (Test-Path -LiteralPath $profilesDir)) {
    Write-Host "FAIL: Profiles directory missing: $profilesDir" -ForegroundColor Red
    $failed = $true
} else {
    $profileFiles = @(Get-ChildItem -LiteralPath $profilesDir -Filter "*.json" -File)
    $badProfiles = @()
    foreach ($pf in $profileFiles) {
        try {
            $null = Get-Content -LiteralPath $pf.FullName -Raw -Encoding UTF8 | ConvertFrom-Json
        } catch {
            $badProfiles += "$($pf.Name): $($_.Exception.Message)"
        }
    }
    if ($badProfiles.Count -gt 0) {
        Write-Host "FAIL: Invalid JSON in stereix-client/profiles/:" -ForegroundColor Red
        $badProfiles | ForEach-Object { Write-Host "  $_" -ForegroundColor Red }
        $failed = $true
    } else {
        Write-Host "PASS: All $($profileFiles.Count) profile JSON files parsed cleanly" -ForegroundColor Green
    }
}

if ($failed) {
    Write-Error "License firewall / profile verification failed."
    exit 1
}

Write-Host "License firewall and profile checks passed!" -ForegroundColor Green
exit 0
