<#
.SYNOPSIS
    Unified build, test, mechanical lint, and optional GPU smoke check for renderer-for-game-engine.
.EXAMPLE
    powershell -NoProfile -File scripts/check.ps1
    powershell -NoProfile -File scripts/check.ps1 -Tier All -Reconfigure
    powershell -NoProfile -File scripts/check.ps1 -Smoke
    powershell -NoProfile -File scripts/check.ps1 -LintOnly
#>
[CmdletBinding()]
param(
    [ValidateSet('Debug', 'Development', 'Release', 'All')]
    [string]$Tier = 'Debug',

    [switch]$LintOnly,
    [switch]$SkipBuild,
    [switch]$SkipTests,
    [switch]$Reconfigure,
    [switch]$Smoke
)

$ErrorActionPreference = 'Stop'
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path

function Find-VcVars64 {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (Test-Path $vswhere) {
        $installPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2>$null
        if ($installPath) {
            $candidate = Join-Path $installPath 'VC\Auxiliary\Build\vcvars64.bat'
            if (Test-Path $candidate) {
                return $candidate
            }
        }
    }
    $fallbacks = @(
        'C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat',
        'C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat',
        'C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat',
        'C:\Program Files\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvars64.bat',
        'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat'
    )
    foreach ($f in $fallbacks) {
        if (Test-Path $f) {
            return $f
        }
    }
    throw 'Could not locate vcvars64.bat. Install Visual Studio C++ Build Tools.'
}

function Invoke-MechanicalLint {
    Write-Host '=== Running mechanical standards checks ==='
    $failed = $false

    # 1. Glossary drift check: Backbuffer -> SwapchainImage (GLOSSARY.md)
    $codeFiles = Get-ChildItem -Path (Join-Path $repoRoot 'src'), (Join-Path $repoRoot 'tests') -Recurse -Include *.hpp, *.cpp
    $backbufferHits = $codeFiles | Select-String -Pattern 'Backbuffer|backbuffer'
    if ($backbufferHits) {
        Write-Host '[FAIL] Glossary drift detected (use SwapchainImage instead of Backbuffer):' -ForegroundColor Red
        $backbufferHits | ForEach-Object { Write-Host "  $($_.Path):$($_.LineNumber): $($_.Line.Trim())" }
        $failed = $true
    } else {
        Write-Host '[OK] Glossary terminology check (no Backbuffer drift)'
    }

    # 2. Compile-time header isolation guards must remain intact
    $requiredGuards = @(
        'src\rhi\null\null_backend.cpp',
        'src\core\renderer.cpp',
        'src\host\main.cpp',
        'tests\test_isolation.cpp'
    )
    foreach ($rel in $requiredGuards) {
        $full = Join-Path $repoRoot $rel
        if (-not (Test-Path $full) -or -not (Select-String -Path $full -Pattern '__has_include' -Quiet)) {
            Write-Host "[FAIL] Missing compile-time __has_include isolation guard in $rel" -ForegroundColor Red
            $failed = $true
        }
    }
    if (-not $failed) {
        Write-Host '[OK] Compile-time header isolation guards intact'
    }

    if ($failed) {
        exit 1
    }
}

Invoke-MechanicalLint
if ($LintOnly) {
    exit 0
}

$tiers = if ($Tier -eq 'All') { @('Debug', 'Development', 'Release') } else { @($Tier) }
$vcvars = Find-VcVars64
$configureScript = Join-Path $PSScriptRoot 'configure-worktree.ps1'

Push-Location $repoRoot
try {
    foreach ($t in $tiers) {
        $rulesNinja = Join-Path $repoRoot "build\$t\CMakeFiles\rules.ninja"
        $needsConfigure = $Reconfigure -or -not (Test-Path $rulesNinja)

        if (-not $needsConfigure -and (Test-Path $rulesNinja)) {
            $rawBytes = [System.IO.File]::ReadAllBytes($rulesNinja)
            # Detect either raw GBK (0xD7 0xA2 0xD2 0xE2) or double-encoded UTF-8 mojibake (0xE5 0xA8 0x89 0xE3 0x84 0xA6)
            $hasMojibake = $false
            for ($i = 0; $i -le $rawBytes.Length - 6; $i++) {
                if (($rawBytes[$i] -eq 0xD7 -and $rawBytes[$i + 1] -eq 0xA2 -and $rawBytes[$i + 2] -eq 0xD2 -and $rawBytes[$i + 3] -eq 0xE2) -or
                    ($rawBytes[$i] -eq 0xE5 -and $rawBytes[$i + 1] -eq 0xA8 -and $rawBytes[$i + 2] -eq 0x89 -and $rawBytes[$i + 3] -eq 0xE3 -and $rawBytes[$i + 4] -eq 0x84 -and $rawBytes[$i + 5] -eq 0xA6)) {
                    $hasMojibake = $true
                    break
                }
            }
            if ($hasMojibake) {
                Write-Host "[WARN] Detected mojibake msvc_deps_prefix in build\$t\CMakeFiles\rules.ninja; reconfiguring with UTF-8..." -ForegroundColor Yellow
                $needsConfigure = $true
            }
        }

        if ($needsConfigure) {
            & $configureScript -Preset $t -Fresh
            if ($LASTEXITCODE -ne 0) {
                exit $LASTEXITCODE
            }
        }

        if (-not $SkipBuild) {
            Write-Host "=== Building preset '$t' ==="
            $buildCmd = "chcp 65001 >nul && call `"$vcvars`" >nul && cmake --build --preset $t"
            & cmd /c $buildCmd
            if ($LASTEXITCODE -ne 0) {
                exit $LASTEXITCODE
            }
        }

        if (-not $SkipTests) {
            Write-Host "=== Running tests for preset '$t' ==="
            & ctest --preset $t --output-on-failure
            if ($LASTEXITCODE -ne 0) {
                exit $LASTEXITCODE
            }
        }
    }

    if ($Smoke) {
        $hostExe = Join-Path $repoRoot 'build\Debug\mvp_host.exe'
        if (-not (Test-Path $hostExe)) {
            throw "Smoke check requires Debug build ($hostExe not found)."
        }

        Write-Host '=== Running GPU smoke check (Procedural UV Sphere, 40 frames) ==='
        & $hostExe --smoke-frames=40
        if ($LASTEXITCODE -ne 0) {
            exit $LASTEXITCODE
        }

        $fixtureGlb = Join-Path $repoRoot 'tests\fixtures\BoxTextured.glb'
        if (Test-Path $fixtureGlb) {
            Write-Host '=== Running GPU smoke check (BoxTextured.glb fixture, 20 frames) ==='
            & $hostExe --model=$fixtureGlb --smoke-frames=20
            if ($LASTEXITCODE -ne 0) {
                exit $LASTEXITCODE
            }
        }
    }
} finally {
    Pop-Location
}

Write-Host '=== All checks passed ===' -ForegroundColor Green
