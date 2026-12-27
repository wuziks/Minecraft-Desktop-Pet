# M0 performance sampler for pet.exe (Windows reference machine).
# Samples process CPU/memory/handles/threads once per interval and summarizes an
# optional PET_DUMP_FRAMES directory (draw/vertex/tag coverage).
param(
    [string]$Exe = ".\build\Release\pet.exe",
    [int]$Seconds = 60,
    [int]$IntervalMs = 1000,
    [string]$OutCsv = ".\perf_sample.csv",
    [string]$AppData = "",
    [string]$DumpDir = ""
)

$ErrorActionPreference = "Stop"
if (-not (Test-Path $Exe)) { throw "pet.exe not found: $Exe" }
if ($AppData) { $env:APPDATA = $AppData }
if ($DumpDir) {
    if (-not (Test-Path $DumpDir)) { New-Item -ItemType Directory -Force -Path $DumpDir | Out-Null }
    $env:PET_DUMP_FRAMES = $DumpDir
    if (-not $env:PET_DUMP_FRAMES_MAX) { $env:PET_DUMP_FRAMES_MAX = "600" }
}

$exePath = (Resolve-Path $Exe).Path
$p = Start-Process -FilePath $exePath -PassThru
$start = Get-Date
$rows = @()
$prevCpu = 0.0
$prevT = $start
Start-Sleep -Milliseconds 500
if (-not $p.HasExited) {
    $p.Refresh()
    $prevCpu = $p.TotalProcessorTime.TotalSeconds
    $prevT = Get-Date
}

while (-not $p.HasExited -and ((Get-Date) - $start).TotalSeconds -lt $Seconds) {
    Start-Sleep -Milliseconds $IntervalMs
    if ($p.HasExited) { break }
    $p.Refresh()
    $now = Get-Date
    $cpu = $p.TotalProcessorTime.TotalSeconds
    $dt = ($now - $prevT).TotalSeconds
    $cpuPct = 0.0
    if ($dt -gt 0.001) {
        $cpuPct = (($cpu - $prevCpu) / $dt) * 100.0 / [Environment]::ProcessorCount
    }
    $prevCpu = $cpu
    $prevT = $now

    $gpuMb = $null
    try {
        $samples = (Get-Counter "\GPU Process Memory(pid_$($p.Id)*)\Dedicated Usage" -ErrorAction Stop).CounterSamples
        if ($samples) {
            $sum = ($samples | Measure-Object -Property CookedValue -Sum).Sum
            $gpuMb = [math]::Round($sum / 1MB, 1)
        }
    } catch { $gpuMb = $null }

    $rows += [pscustomobject]@{
        t_s            = [math]::Round(($now - $start).TotalSeconds, 2)
        working_set_mb = [math]::Round($p.WorkingSet64 / 1MB, 1)
        private_mb     = [math]::Round($p.PrivateMemorySize64 / 1MB, 1)
        cpu_pct        = [math]::Round($cpuPct, 1)
        handles        = $p.HandleCount
        threads        = $p.Threads.Count
        gpu_dedicated_mb = $gpuMb
    }
}

$exitCode = $null
if ($p.HasExited) { $exitCode = $p.ExitCode } else { $p.Kill(); $p.WaitForExit() }

if ($rows.Count -eq 0) {
    Write-Warning "no samples collected (process exited early)"
    exit 1
}
$rows | Export-Csv -Path $OutCsv -NoTypeInformation -Encoding UTF8

$ws = $rows | Measure-Object -Property working_set_mb -Minimum -Maximum -Average
$priv = $rows | Measure-Object -Property private_mb -Minimum -Maximum -Average
$cpuStat = $rows | Measure-Object -Property cpu_pct -Average -Maximum
Write-Host ("samples={0} seconds={1} working_set_mb min={2} max={3} avg={4} private_mb avg={5} cpu_pct avg={6} max={7}" -f `
    $rows.Count, $Seconds, [math]::Round($ws.Minimum, 1), [math]::Round($ws.Maximum, 1), [math]::Round($ws.Average, 1), `
    [math]::Round($priv.Average, 1), [math]::Round($cpuStat.Average, 1), [math]::Round($cpuStat.Maximum, 1))

if ($DumpDir -and (Test-Path $DumpDir)) {
    $maxDraws = 0
    $maxTotal = 0
    $tags = @()
    $frames = 0
    Get-ChildItem $DumpDir -Filter *.jsonl -ErrorAction SilentlyContinue | ForEach-Object {
        $tag = $_.BaseName
        $tags += $tag
        Get-Content $_.FullName -Encoding UTF8 -ErrorAction SilentlyContinue | ForEach-Object {
            try {
                $o = $_ | ConvertFrom-Json
                $frames++
                if ($o.draws -gt $maxDraws) { $maxDraws = [int]$o.draws }
                if ($o.total -gt $maxTotal) { $maxTotal = [int]$o.total }
            } catch { }
        }
    }
    Write-Host ("frame dump: tags={0} frames={1} max_draws={2} max_vertices={3}" -f ($tags -join ","), $frames, $maxDraws, $maxTotal)
}
Write-Host "csv: $OutCsv"
