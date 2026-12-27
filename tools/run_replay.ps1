# M0 replay runner: builds an isolated fixture, runs pet.exe with PET_REPLAY,
# and prints the state hash log. Requires Python 3 for fixture creation.
param(
    [string]$Exe = ".\build\Release\pet.exe",
    [Parameter(Mandatory = $true)][string]$Script,
    [string]$Fixture = (Join-Path $env:TEMP "pet_m0_fixture"),
    [string]$Out = (Join-Path $env:TEMP "pet_replay.log"),
    [int]$TimeoutSec = 180
)

$ErrorActionPreference = "Stop"
$exePath = (Resolve-Path $Exe).Path
$scriptPath = (Resolve-Path $Script).Path
$python = (Get-Command python -ErrorAction Stop).Source

& $python (Join-Path $PSScriptRoot "make_replay_fixture.py") $Fixture --force | Out-Null
if ($LASTEXITCODE -ne 0) { throw "fixture creation failed" }

$env:APPDATA = (Join-Path $Fixture "appdata")
$env:PET_REPLAY = $scriptPath
$env:PET_REPLAY_OUT = [System.IO.Path]::GetFullPath($Out)
if (Test-Path $env:PET_REPLAY_OUT) { Remove-Item $env:PET_REPLAY_OUT -Force }

$p = Start-Process -FilePath $exePath -PassThru
if (-not $p.WaitForExit($TimeoutSec * 1000)) {
    $p.Kill()
    throw "pet.exe did not exit within $TimeoutSec s (script=$Script)"
}
Write-Host "pet.exe exit code: $($p.ExitCode)"
if (Test-Path $env:PET_REPLAY_OUT) {
    Get-Content $env:PET_REPLAY_OUT
} else {
    Write-Warning "no replay output at $env:PET_REPLAY_OUT"
}
exit $p.ExitCode
