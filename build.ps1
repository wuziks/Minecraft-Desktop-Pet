$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$buildDir = Join-Path $root "build"
$cachePath = Join-Path $buildDir "CMakeCache.txt"

# Detect the newest installed Visual Studio (VS2026 / major 18+ preferred, VS2022 / major 17 fallback).
$vsInfo = $null
$vswhereCandidates = @()
if (${env:ProgramFiles(x86)}) {
    $vswhereCandidates += (Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe")
}
if ($env:ProgramFiles) {
    $vswhereCandidates += (Join-Path $env:ProgramFiles "Microsoft Visual Studio\Installer\vswhere.exe")
}
$vswhere = $null
foreach ($p in $vswhereCandidates) {
    if ($p -and (Test-Path $p)) { $vswhere = $p; break }
}
if ($vswhere) {
    $json = $null
    try {
        $json = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -format json 2>$null
    } catch { $json = $null }
    if (-not $json) {
        try {
            $json = & $vswhere -latest -products * -requires Microsoft.Component.MSBuild -format json 2>$null
        } catch { $json = $null }
    }
    if ($json) {
        try {
            $list = @($json | ConvertFrom-Json)
            if ($list.Count -gt 0) { $vsInfo = $list[0] }
        } catch { $vsInfo = $null }
    }
}

$vsVersion = ""
$vsMajor = 0
$vsPath = ""
if ($vsInfo) {
    if ($vsInfo.installationVersion) { $vsVersion = [string]$vsInfo.installationVersion }
    if ($vsInfo.installationPath) { $vsPath = [string]$vsInfo.installationPath }
    if ($vsVersion) {
        try { $vsMajor = [int]($vsVersion.Split('.')[0]) } catch { $vsMajor = 0 }
    }
}

# Prefer the CMake bundled with the detected Visual Studio so it understands the same generator.
$cmake = $null
if ($vsPath) {
    $candidate = Join-Path $vsPath "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
    if (Test-Path $candidate) { $cmake = $candidate }
}
if (-not $cmake) {
    $cmd = Get-Command cmake -ErrorAction SilentlyContinue
    if ($cmd) { $cmake = $cmd.Source }
}
if (-not $cmake) {
    throw "CMake not found. Install Visual Studio 2026 or Visual Studio 2022 with the 'Desktop development with C++' workload, or add cmake to PATH."
}

# Only pin the generator name for versions we can verify (VS 17 -> VS 2022).
# For VS2026+ leave -G out and let CMake pick its default generator; print the actual one from CMakeCache.txt.
$generator = $null
if ($vsMajor -eq 17) {
    $generator = "Visual Studio 17 2022"
}

if ($vsInfo) {
    Write-Host "[build] Visual Studio detected: $vsVersion ($vsPath)"
    if ($generator) {
        Write-Host "[build] selected generator: $generator"
    } else {
        Write-Host "[build] VS major ${vsMajor}: generator name not hardcoded; using CMake default generator"
    }
} else {
    Write-Host "[build] Visual Studio not detected via vswhere; using CMake default generator"
}
Write-Host "[build] cmake: $cmake"

$configureArgs = @("-S", $root, "-B", $buildDir, "-A", "x64")
if ($generator) {
    $configureArgs = @("-S", $root, "-B", $buildDir, "-G", $generator, "-A", "x64")
}
& $cmake @configureArgs
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$actualGenerator = $null
if (Test-Path $cachePath) {
    $m = Select-String -Path $cachePath -Pattern '^CMAKE_GENERATOR:INTERNAL=(.+)$' -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($m) { $actualGenerator = $m.Matches[0].Groups[1].Value.Trim() }
}
if ($actualGenerator) {
    Write-Host "[build] actual CMake generator (CMakeCache.txt): $actualGenerator"
} else {
    Write-Warning "[build] could not read CMAKE_GENERATOR from $cachePath"
}

& $cmake --build $buildDir --config Release --parallel
exit $LASTEXITCODE
