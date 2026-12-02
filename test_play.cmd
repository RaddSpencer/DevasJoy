@echo off
rem Dev test session: play any episode and keep everything needed to follow up on performance drops and visual bugs.
rem   - Settings come from asura.ini (set them in host\build\asura_launcher.exe, e.g. everything at maximum).
rem   - Starts from the completed save (saves_complete\SAVEDATA.DAT copied over the installed save, as test runs do): every episode is
rem     open in the Episode Menu. Logos skipped.
rem   - The log, logs\play_<date>_<time>.log, has a [hitch] line for every late frame (what the frame spent its time on: game thread,
rem     draw submission, GPU / present, texture uploads, shader compiles, file reads), GPU time per pass every 300 frames ([gpuprof]),
rem     and [perf] / [msaa] / [vram] lines. Every hitch over 150 ms also saves a picture: host\build\_debug_capture\hitches\.
rem   - The pad is recorded to replays\play_<date>_<time>.txt, so a spot can be played back later (ASURA_INPUTPLAY).
rem   - Visual bug (flicker, missing objects...): press F9 right after it. The last 150 frames (2.5 s: pictures and every frame's draw
rem     list) go to host\build\_debug_capture\f9_<frame>\. Note the episode and what you saw.
rem   - Back/Select skips cutscenes.
rem Afterwards: tools\play_report.cmd (the newest log), or tools\play_report.cmd logs\play_<date>_<time>.log, summarises the drops.
setlocal
cd /d "%~dp0"
for /f "delims==" %%v in ('set ASURA_ 2^>nul') do set "%%v="
for /f %%t in ('powershell -NoProfile -Command "Get-Date -Format yyyyMMdd_HHmmss"') do set STAMP=%%t
set ASURA_SAVESEED=saves_complete\SAVEDATA.DAT
set ASURA_SKIPINTRO=1
set ASURA_GPUPROF=1
set ASURA_INPUTREC=replays\play_%STAMP%.txt
set ASURA_LOGFILE=logs\play_%STAMP%.log
echo Log logs\play_%STAMP%.log, input replays\play_%STAMP%.txt. F9 after a visual bug.
start "" "%~dp0host\build\asura.exe" --log
