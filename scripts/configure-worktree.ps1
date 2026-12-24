<#
.SYNOPSIS
    Configure CMake for this repo or an offline git worktree on Windows (MSVC + Ninja).
.DESCRIPTION
    Auto-locates vcvars64.bat via vswhere.exe, forces UTF-8 console codepage and /utf-8
    init flags so Ninja's msvc_deps_prefix matches cl.exe /showIncludes cleanly, and
    reuses the main repository's build/_deps/*-src cache in offline mode when present.
#>
[CmdletBinding()]
param(
    [ValidateSet('Debug', 'Development', 'Release')]
    [string]$Preset = 'Debug',

    [string]$MainRepo = '',

    [switch]$Fresh,

    [switch]$Online
)

$ErrorActionPreference = 'Stop'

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

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$vcvars = Find-VcVars64

if (-not $MainRepo) {
    $commonGitDir = (& git -C $repoRoot rev-parse --git-common-dir 2>$null)
    if ($LASTEXITCODE -eq 0 -and $commonGitDir) {
        if (-not [System.IO.Path]::IsPathRooted($commonGitDir)) {
            $commonGitDir = Join-Path $repoRoot $commonGitDir
        }
        $MainRepo = Split-Path -Parent (Resolve-Path $commonGitDir).Path
    } else {
        $MainRepo = $repoRoot
    }
}

$buildDir = Join-Path $repoRoot "build\$Preset"
if ($Fresh -and (Test-Path $buildDir)) {
    Write-Host "Cleaning CMake cache in $buildDir..."
    Remove-Item -Force -ErrorAction SilentlyContinue (Join-Path $buildDir 'CMakeCache.txt')
    Remove-Item -Recurse -Force -ErrorAction SilentlyContinue (Join-Path $buildDir 'CMakeFiles')
    Remove-Item -Force -ErrorAction SilentlyContinue (Join-Path $buildDir 'build.ninja')
}

$cmakeArgs = @(
    '--preset', $Preset,
    '-DCMAKE_C_FLAGS_INIT=/utf-8',
    '-DCMAKE_CXX_FLAGS_INIT=/utf-8'
)

if (-not $Online) {
    $depsDir = Join-Path $MainRepo 'build\_deps'
    $depMap = [ordered]@{
        'VOLK'                  = 'volk-src'
        'VULKANMEMORYALLOCATOR' = 'vulkanmemoryallocator-src'
        'GLM'                   = 'glm-src'
        'GLFW'                  = 'glfw-src'
        'FASTGLTF'              = 'fastgltf-src'
        'STB'                   = 'stb-src'
        'DOCTEST'               = 'doctest-src'
    }

    $allPresent = $true
    $offlineArgs = @('-DFETCHCONTENT_FULLY_DISCONNECTED=ON')
    foreach ($kv in $depMap.GetEnumerator()) {
        $srcPath = Join-Path $depsDir $kv.Value
        if (-not (Test-Path $srcPath)) {
            $allPresent = $false
            break
        }
        $normalized = $srcPath.Replace('\', '/')
        $offlineArgs += "-DFETCHCONTENT_SOURCE_DIR_$($kv.Key)=$normalized"
    }

    if ($allPresent) {
        Write-Host "Using offline FetchContent cache from $depsDir"
        $cmakeArgs += $offlineArgs
    } else {
        Write-Host "Offline cache incomplete under $depsDir; configuring online."
    }
}

$argLine = ($cmakeArgs | ForEach-Object {
    if ($_ -match '\s') { '"' + $_ + '"' } else { $_ }
}) -join ' '

$cmdLine = "chcp 65001 >nul && call `"$vcvars`" >nul && cmake $argLine"
Write-Host "Configuring preset '$Preset'..."
Push-Location $repoRoot
try {
    & cmd /c $cmdLine
    if ($LASTEXITCODE -ne 0) {
        exit $LASTEXITCODE
    }
} finally {
    Pop-Location
}
