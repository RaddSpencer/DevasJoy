@echo off
rem Summary of a test_play.cmd session: tools\play_report.cmd [logs\play_<date>_<time>.log] (default: the newest). Also saved beside the log.
setlocal
cd /d "%~dp0.."
powershell -NoProfile -ExecutionPolicy Bypass -Command "& '%~dp0play_report.ps1' '%~1' | Tee-Object -Variable r; $l = if ('%~1') { '%~1' } else { (Get-ChildItem logs -Filter 'play_*.log' | Sort-Object LastWriteTime | Select-Object -Last 1).FullName }; if ($l) { $r | Set-Content -Encoding utf8 ($l -replace '\.log$', '_report.txt') }"
pause
