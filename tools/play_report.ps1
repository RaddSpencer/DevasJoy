# Summary of a test session's log (test_play.cmd): where the frame rate dropped and why.
# usage: powershell -ExecutionPolicy Bypass -File tools\play_report.ps1 [logs\play_<date>_<time>.log]   (default: the newest logs\play_*.log)
#   - frame-rate windows ([perf], every 300 frames) that missed the target
#   - late frames ([hitch]) by cause, and the worst ones with their breakdown
#   - frames the GPU itself couldn't finish in time ([gpuprof], every 300 frames) with the passes that cost most
#   - video memory, MSAA use, and the F9 captures and hitch pictures saved during the session
param([string]$Log = "")
$repo = Split-Path -Parent $PSScriptRoot
if (-not $Log) { $Log = (Get-ChildItem (Join-Path $repo 'logs') -Filter 'play_*.log' | Sort-Object LastWriteTime | Select-Object -Last 1).FullName }
if (-not $Log -or -not (Test-Path $Log)) { throw "No log found (run test_play.cmd first, or give the log's path)" }
$lines = Get-Content $Log
$fps = 60
$t = { param($f) $s = [math]::Floor($f / $fps); '{0}:{1:00}' -f [math]::Floor($s / 60), ($s % 60) }
"Log: $Log"
$ver = $lines | Where-Object { $_ -like '[version]*' } | Select-Object -First 1; if ($ver) { $ver }

# ---- frame rate per 300 frames ----
$perf = foreach ($l in $lines) { if ($l -match '^\[perf\] frame=(\d+) fps=([\d.]+) ms/frame=([\d.]+).*draw=([\d.]+).*present=([\d.]+)') { [pscustomobject]@{ f = [int]$matches[1]; fps = [double]$matches[2]; draw = [double]$matches[4]; present = [double]$matches[5] } } }
if ($perf) {
    $max = ($perf | Measure-Object fps -Maximum).Maximum; $target = if ($max -gt 45) { 60 } else { 30 }; $script:fps = $target
    $low = @($perf | Where-Object { $_.fps -lt $target - 1 })
    "`n== Frame rate: $($perf.Count) windows of 300 frames, $($low.Count) below $target fps (lowest $([math]::Round(($perf | Measure-Object fps -Minimum).Minimum, 1)))"
    foreach ($p in $low) { "  frame {0,6} (~{1})  {2,5} fps   present wait {3} ms{4}" -f $p.f, (& $t $p.f), $p.fps, $p.present, $(if ($p.present -gt 4) { " (GPU-bound)" } else { "" }) }
}

# ---- late frames ----
$h = foreach ($l in $lines) {
    if ($l -match '^\[hitch\] frame=(\d+) ms=([\d.]+).*\| draw=([\d.]+) tex=([\d.]+).*resolve=([\d.]+) present=([\d.]+) prep=([\d.]+) waits=([\d.]+) other=([\d.]+) \| uploads=(\d+) upKB=(\d+) compiles=(\d+).*reads=(\d+) readKB=(\d+) readms=([\d.]+) level=(\S+)') {
        $c = @{ 'game thread (the game''s own code, loading)' = [double]$matches[9]; 'draw submission (CPU)' = [double]$matches[3] - [double]$matches[4];
                'GPU / present wait' = [double]$matches[6]; 'texture uploads' = [double]$matches[4]; 'waiting on the game' = [double]$matches[8] }
        $cause = ($c.GetEnumerator() | Sort-Object Value -Descending | Select-Object -First 1).Key
        if ([int]$matches[12] -gt 0) { $cause = 'shader compile' }
        if ($l.Contains('capture=1')) { $cause = 'F9 / picture saving (the capture itself)' }
        [pscustomobject]@{ f = [int]$matches[1]; ms = [double]$matches[2]; cause = $cause; uploadKB = [int]$matches[11]; readKB = [int]$matches[14]; level = $matches[16]; line = $l }
    }
}
"`n== Late frames: $(@($h).Count)"
if ($h) {
    $h | Group-Object cause | Sort-Object Count -Descending | ForEach-Object { "  {0,4} x {1}  (worst {2} ms)" -f $_.Count, $_.Name, ($_.Group | Measure-Object ms -Maximum).Maximum }
    "`n  The 25 worst:"
    foreach ($x in ($h | Sort-Object ms -Descending | Select-Object -First 25)) {
        "  frame {0,6} (~{1})  {2,6} ms  {3}{4}{5}" -f $x.f, (& $t $x.f), $x.ms, $x.cause, $(if ($x.uploadKB) { ", uploads $($x.uploadKB) KB" } else { '' }), $(if ($x.readKB -gt 512) { ", disc reads $($x.readKB) KB" } else { '' })
    }
}

# ---- GPU time ----
$gp = @(); for ($i = 0; $i -lt $lines.Count; $i++) {
    if ($lines[$i] -match '^\[gpuprof\] frame=(\d+) scale=(\d+): GPU ([\d.]+) ms') {
        $m = $matches.Clone(); $top = @(); for ($k = 1; $k -le 3 -and $i + $k -lt $lines.Count; $k++) { if ($lines[$i + $k] -match '^\[gpuprof\]\s+([\d.]+) ms\s+(.*)$') { $top += "$($matches[2]) $($matches[1])" } }
        $gp += [pscustomobject]@{ f = [int]$m[1]; scale = $m[2]; ms = [double]$m[3]; top = $top -join '; ' }
    }
}
if ($gp) {
    $budget = 1000.0 / $script:fps
    $over = @($gp | Where-Object { $_.ms -gt $budget * 0.9 })
    "`n== GPU time (average per 300 frames, scale $($gp[0].scale)x): highest $(($gp | Measure-Object ms -Maximum).Maximum) ms of a $([math]::Round($budget, 1)) ms budget; $($over.Count) windows above 90%"
    foreach ($g in ($over | Sort-Object ms -Descending | Select-Object -First 10)) { "  frame {0,6} (~{1})  {2,6} ms   {3}" -f $g.f, (& $t $g.f), $g.ms, $g.top }
}

# ---- memory, MSAA, captures ----
$vr = $lines | Where-Object { $_ -like '[vram]*' } | ForEach-Object { if ($_ -match 'usage=(\d+)MB budget=(\d+)MB') { [pscustomobject]@{ u = [int]$matches[1]; b = [int]$matches[2] } } }
if ($vr) { "`n== Video memory: up to $(($vr | Measure-Object u -Maximum).Maximum) MB of $($vr[0].b) MB" }
$ms = $lines | Where-Object { $_ -like '[msaa]*' } | Select-Object -Last 1; if ($ms) { "== MSAA, last: " + $ms.Substring(7) }
$cap = Join-Path $repo 'host\build\_debug_capture'
$start = (Get-Item $Log).CreationTime
if (Test-Path $cap) {
    $f9 = @(Get-ChildItem $cap -Directory -Filter 'f9_*' | Where-Object { $_.CreationTime -ge $start })
    "`n== F9 captures this session: $($f9.Count)"; foreach ($d in $f9) { "  $($d.FullName)" }
    $hp = @(Get-ChildItem -Include '*.bmp','*.png' -Path (Join-Path $cap 'hitches\*') -ErrorAction SilentlyContinue | Where-Object { $_.LastWriteTime -ge $start })
    if ($hp) { "== Hitch pictures this session: $($hp.Count) in $(Join-Path $cap 'hitches')" }
}
