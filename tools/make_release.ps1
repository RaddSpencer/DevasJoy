# Builds the recomp and gathers a package that can be handed out and run anywhere:
#   release\AsurasWrathRecomp-<version>\        the folder
#   release\AsurasWrathRecomp-<version>-Windows-x64.zip     the same, zipped, to send (RecompLauncher picks the zip by the system in its name)
#   release\AsurasWrathRecomp-<version>-Windows-x64.zip.sha256.txt
# Contents:
#   asura.exe, asura_setup.exe       the recomp and its setup, stamped with the version and commit (host\version.h)
#   asura_launcher.exe               settings (the Options overlay's, plus the language) and Play, before the game (host\launcher.cpp)
#   avcodec/avutil/swresample DLLs   FFmpeg (LGPL), the XMA audio decoder
#   msvcp140/vcruntime140 DLLs       the Visual C++ runtime, deployed beside the exes (allowed by Microsoft's redistribution terms)
#   asura_d3dcompiler_47.dll         the Windows SDK's redistributable HLSL compiler (Redist\D3D\x64), renamed so Wine/Proton loads it
#                                    instead of its own built-in d3dcompiler_47 (see load_compiler in host\xenos.cpp)
#   shader_manifest.txt              the record of shaders the game uses (no game code: keys into the player's own files), compiled on first start
#   recomplauncher.json              how RecompLauncher sets the game up, shows its settings and starts it (top of the package)
#   README.txt, BETA_TESTING.txt, asura_debug.cmd (starts with a log), licenses\
# No game files or anything made from them go in: the player's own copy is unpacked by asura_setup.exe into that folder (game\, private\).
# Not included: assets\prompts (PlayStation / Switch button prompts made from the game's own icons by tools\make_prompts.ps1).
#
# usage: powershell -ExecutionPolicy Bypass -File tools\make_release.ps1 [-Version 0.1.0-beta.1] [-AllowDirty] [-NoBuild] [-Out <folder>]
#   It refuses to build from uncommitted changes to tracked files (the package must match a commit) unless -AllowDirty (the commit is then
#   marked "-dirty"). -NoBuild packages host\build as it is, without the version stamp.
#   -SignThumbprint <SHA-1 of a code-signing certificate in the user's certificate store>: signs the three programs (Authenticode, SHA-256,
#   timestamped by -TimestampUrl). A signature is what antivirus programs and SmartScreen trust most. Without it the package is unsigned, as before.
param([string]$Version = "0.1.0-beta.1", [switch]$AllowDirty, [switch]$NoBuild, [string]$Out = "", [string]$SignThumbprint = "", [string]$TimestampUrl = "http://timestamp.digicert.com")
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$name = "AsurasWrathRecomp-$Version"
if (-not $Out) { $Out = Join-Path $repo "release\$name" }
$build = Join-Path $repo 'host\build'

Push-Location $repo
try {
    $commit = (git rev-parse --short HEAD).Trim()
    $dirty = (git status --porcelain --untracked-files=no) -ne $null
} finally { Pop-Location }
if ($dirty) {
    if (-not $AllowDirty) { throw "Uncommitted changes to tracked files: commit them first, or pass -AllowDirty (the package would not match commit $commit)." }
    $commit += "-dirty"
}

if (-not $NoBuild) {
    # stamp the version for this build only (host\version.h); emptied again afterwards so ordinary builds say "dev"
    $stamp = Join-Path $repo 'host\generated\build_version.h'
    # ASURA_VERSION_NUM: the numbers for the programs' version information (version.rc), e.g. 0.1.0-beta.3 -> 0,1,0,3
    $nums = @([regex]::Matches($Version, '\d+') | ForEach-Object { $_.Value } | Select-Object -First 4); while ($nums.Count -lt 4) { $nums += '0' }
    "// written by tools\make_release.ps1; emptied after the release build`n#define ASURA_VERSION `"$Version`"`n#define ASURA_COMMIT `"$commit`"`n#define ASURA_VERSION_NUM $($nums -join ',')" |
        Set-Content -Encoding ascii $stamp
    # version.h includes the stamp only if it exists, which Ninja's dependency lists don't see: touch version.h so everything using it rebuilds,
    # now and again after the stamp is gone
    $versionH = Join-Path $repo 'host\version.h'
    (Get-Item $versionH).LastWriteTime = Get-Date
    try {
        & cmd /c "`"$repo\host\build.cmd`""
        if ($LASTEXITCODE -ne 0) { throw "build failed" }
    } finally { '// no version stamp' | Set-Content -Encoding ascii $stamp; (Get-Item $versionH).LastWriteTime = Get-Date }
    if (-not (Select-String -Path "$build\asura.exe" -Pattern $Version -SimpleMatch -Quiet)) { throw "asura.exe does not carry version $Version" }
}

if (Test-Path $Out) {
    # keep a player's unpacked files if the release folder was used for a test install; replace only what this script puts there
    Get-ChildItem $Out -File | Where-Object { $_.Name -match '\.(exe|dll|txt|cmd)$' } | Remove-Item -Force
    if (Test-Path "$Out\licenses") { Remove-Item -Recurse -Force "$Out\licenses" }
} else { New-Item -ItemType Directory -Force $Out | Out-Null }

Copy-Item "$build\asura.exe", "$build\asura_setup.exe", "$build\asura_launcher.exe" $Out
Copy-Item "$build\avcodec-*.dll", "$build\avutil-*.dll", "$build\swresample-*.dll" $Out
if (-not (Test-Path "$build\asura_d3dcompiler_47.dll")) { throw "host\build\asura_d3dcompiler_47.dll is missing (the build copies it from the Windows SDK's Redist\D3D\x64)" }
Copy-Item "$build\asura_d3dcompiler_47.dll" $Out
Copy-Item "$repo\shader_manifest.txt" $Out
Get-Content -Raw -Encoding utf8 "$repo\recomplauncher.json" | ConvertFrom-Json | Out-Null   # stops here if it isn't valid JSON
Copy-Item "$repo\recomplauncher.json" $Out

# Visual C++ runtime: the newest x64 CRT folder of the installed Visual Studio
$vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -property installationPath
$crt = Get-ChildItem "$vs\VC\Redist\MSVC\*\x64\Microsoft.VC*.CRT" -Directory | Sort-Object FullName | Select-Object -Last 1
if (-not $crt) { throw "Visual C++ runtime (VC\Redist\MSVC\...\x64\Microsoft.VC*.CRT) not found" }
Copy-Item "$($crt.FullName)\msvcp140.dll", "$($crt.FullName)\vcruntime140.dll", "$($crt.FullName)\vcruntime140_1.dll" $Out

New-Item -ItemType Directory -Force "$Out\licenses" | Out-Null
Copy-Item "$repo\thirdparty\ffmpeg\LICENSE.txt" "$Out\licenses\FFmpeg-LICENSE.txt"
Copy-Item "$repo\thirdparty\libmspack\COPYING.LIB" "$Out\licenses\libmspack-COPYING.LIB.txt"
Copy-Item "$repo\thirdparty\xexpatch\LICENSE-XenonRecomp.md" "$Out\licenses\XenonRecomp-LICENSE.md"
Copy-Item "$repo\thirdparty\xexpatch\unlicense.txt" "$Out\licenses\tiny-AES-c-unlicense.txt"
$ach = "$repo\thirdparty\recompachievements"
Copy-Item "$ach\LICENSE" "$Out\licenses\RecompAchievements-LICENSE.txt"
Copy-Item "$ach\rcheevos\LICENSE" "$Out\licenses\rcheevos-LICENSE.txt"
Copy-Item "$ach\cjson\LICENSE" "$Out\licenses\cJSON-LICENSE.txt"

$built = Get-Date -Format 'yyyy-MM-dd'
@"
Asura's Wrath - PC recompilation
Version $Version (commit $commit, $built) - beta test build, not for redistribution
==========================================================================

You need your own copy of the Xbox 360 game. Nothing from the game is included here.
Beta testers: please read BETA_TESTING.txt too.

Requirements
  - Windows 10 or 11, 64-bit. ("N" editions of Windows need the Media Feature Pack.)
  - A graphics card with Direct3D 11 (feature level 11.0 or newer) and a current driver.
  - An Xbox-compatible controller (XInput). Keyboard and mouse are not supported yet.
    PlayStation and other controllers work through Steam Input or a similar tool.
  - About 11 GB of free space with all DLC (6.2 GB without).
  - Put this folder somewhere you can write to, e.g. C:\Games\AsurasWrath. Not in Program Files.
    Its full path must be at most 140 characters, and plain English letters are safest.

Windows may say "Windows protected your PC" the first time (these programs aren't signed):
choose "More info", then "Run anyway". Some antivirus programs flag new unsigned programs too.

Setup
1. Run asura_setup.exe (or asura.exe, which opens setup the first time).
2. Give it your files: drop them on its window, use Browse..., or type the paths.
     - Asura's Wrath disc image (.iso)        required
     - Episode Pack: Part IV                   strongly recommended (episodes 19-22, the real ending)
     - Episode 11.5, Episode 15.5, Lost Episode 1, Lost Episode 2   optional
   Title update 1 is not needed: setup makes the updated program from the disc image.
   Each file is checked against the known SHA-256: green is good, red is missing or a different version.
   OK unpacks them into this folder.
3. Start asura_launcher.exe: choose the language and settings, then Play. (asura.exe starts the game
   directly with the settings last chosen.) The first start reads the game files and compiles shaders for a few minutes,
   with a progress screen. Later starts go straight in (a new version compiles once more).

Run asura_setup.exe again at any time to add DLC.

With RecompLauncher (https://recomplauncher.com)
  Add the game in the launcher instead and follow its setup screen: choose your disc image and any DLC there.
  You don't need asura_setup.exe or asura_launcher.exe then. Its page for the game has all the settings, and it
  shows the game's 45 achievements. Everything is kept in the recompdata folder of the launcher's install,
  so a copy you set up yourself, as above, is separate. To move saves over, copy the saves folder into recompdata.
  With Story Mode on, or the Burst gauge set to start filled, achievements are Casual instead of Ranked.

Playing
  - Options (resolution, frame rate, anti-aliasing and MSAA, Story Mode, vsync, button labels...): in asura_launcher.exe, or press
    Back/View on the pad or F1 on the title screen.
  - Language: chosen in asura_launcher.exe. English or Japanese with their own voices, or French, German,
    Italian or Spanish text and subtitles over the English voices, as far as your copy of the game has them.
  - Alt+Enter or F11 switches between a window and full screen.
  - To quit, choose QUIT GAME on the main menu (below EXTRAS), or close the window (Alt+F4).

If something goes wrong
  - If the game crashes or stops with an error, it saves a report in the logs folder and says so.
  - To record a log, start asura_debug.cmd instead of asura.exe. The log is saved in the logs folder.
    On Linux or a handheld with Proton/Wine, set ASURA_LOG=1 instead (Steam launch options: ASURA_LOG=1 %command%).
  - Please send the files from the logs folder with a short description of what happened.

Updating to a new build: copy the new files over these. Your game data (game\, private\), saves and
settings stay. Do not copy the game\ or private\ folders to anyone: they hold the game itself.
"@ | Set-Content -Encoding utf8 "$Out\README.txt"

@"
Asura's Wrath recomp - beta testing ($Version, commit $commit)
================================================================

Thank you for testing. This build is for you only: please don't share it, and never share the game\ or
private\ folders that setup creates (they hold the game itself).

What to try
  1. Setup with your own files. Do all of them turn green? If one stays red, tell us which file, where
     you got it (your own console dump, Xenia folder...), and the SHA-256 setup shows for it.
  2. The first start: the "Compiling shaders" screen should reach 100% and the game should start.
     Roughly how long did it take?
  3. Play as far as you like. Episodes 1-3 are the best start; the DLC episodes if you have them.
  4. Options (asura_launcher.exe, or Back/View or F1 on the title screen): Internal Resolution, Multisampling (MSAA), Frame Rate
     30/60, Vsync, full screen (Alt+Enter), Story Mode, Button Labels. Does each change do what it says?
     Language (launcher): do menus, subtitles and voices come up in the language you chose?
  5. Saving and loading: quit and continue later. Does your progress come back?
  6. If you use RecompLauncher: setup from its screen, the settings on the game's page, and achievements.
     Did one unlock when it should? Please tell us which one, and whether it showed as Ranked or Casual.
  7. Performance: turn on Show FPS in Options. Where does it drop below 30 (or 60)?

What we'd like to hear about
  - Crashes, freezes, or the game stopping with an error (a report is saved in logs\).
  - Graphics that look wrong: missing or flickering objects, wrong colours, broken shadows, black screens.
  - Sound problems: missing, repeating, too loud or too quiet.
  - QTEs or controls that don't respond, or a place where you can't continue.
  - Anything confusing in setup or this guide.

How to report
  Start asura_debug.cmd instead of asura.exe so a log is recorded (with Proton/Wine: set ASURA_LOG=1, for example
  Steam launch options ASURA_LOG=1 %command%), then send:

    Version:    $Version (commit $commit)   (also in the window title)
    PC:         Windows version, CPU, graphics card, RAM, display resolution and refresh rate
    Controller: e.g. Xbox Series pad over USB / DualSense through Steam Input
    Where:      episode and roughly where in it (a timestamp from a video is ideal)
    What:       what happened, and what you expected
    Every time? Does it happen again if you replay that part?
    Files:      everything in the logs folder (and a screenshot or short video if you can)

Known issues in this build (no need to report these)
  - Keyboard and mouse are not supported; a controller is required.
  - PlayStation / Switch button prompts are not included; Xbox prompts are shown.
  - Story Mode (automatic QTEs and invincibility) is still being finished: a few QTEs may still show or
    not be answered, and some meters behave differently. You can switch it off in Options.
  - Now and then an object or its lighting appears a moment after a camera cut.
  - Some shadow flicker in places (for example the mountain in an overhead city shot in episode 8,
    which also happens in Xenia).
  - Crowd voice lines can repeat or overlap, and music can be loud compared with voices in some scenes.
  - The first start, and the first start of each new build, takes a few minutes for the shaders.
  - Some distant objects flicker now and then, mostly the golden ships and Gohma in the space battles.
  - Occasional short frame-rate drops at loading points.
  - MSAA smooths the edges of 3D geometry only: small lights and fine texture detail can still shimmer.
"@ | Set-Content -Encoding utf8 "$Out\BETA_TESTING.txt"

@"
@echo off
rem Starts the game with a log (logs\asura_<date>.log), for reporting problems.
cd /d "%~dp0"
set ASURA_SHOTRING=0
start "" "%~dp0asura.exe" --log
"@ | Set-Content -Encoding ascii "$Out\asura_debug.cmd"

# the zip to hand out: everything above, inside a folder of the same name; no game data, logs or caches from a test install
if ($SignThumbprint) {
    $signtool = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin\*\x64\signtool.exe" -ErrorAction SilentlyContinue | Sort-Object FullName | Select-Object -Last 1
    if (-not $signtool) { throw "signtool.exe not found (Windows SDK)" }
    $mine = 'asura.exe', 'asura_launcher.exe', 'asura_setup.exe' | ForEach-Object { "$Out\$_" }
    & $signtool.FullName sign /sha1 $SignThumbprint /fd SHA256 /tr $TimestampUrl /td SHA256 /d "Deva's Joy" /du "https://github.com/RaddSpencer/DevasJoy" $mine
    if ($LASTEXITCODE -ne 0) { throw "signing failed" }
    & $signtool.FullName verify /pa $mine
    if ($LASTEXITCODE -ne 0) { throw "the signatures do not verify" }
}
# Each program's own hash, so that a tester whose antivirus objects can check the file is the published one
Get-ChildItem $Out -File | Where-Object { $_.Extension -in '.exe', '.dll' } | Sort-Object Name |
    ForEach-Object { "$((Get-FileHash -Algorithm SHA256 $_.FullName).Hash.ToLower())  $($_.Name)" } | Set-Content -Encoding ascii "$Out\SHA256SUMS.txt"
$zipName = "$name-Windows-x64.zip"
$zip = Join-Path (Split-Path -Parent $Out) $zipName
if (Test-Path $zip) { Remove-Item -Force $zip }
$stage = Join-Path ([IO.Path]::GetTempPath()) "asura_release_$([guid]::NewGuid().ToString('N'))"
New-Item -ItemType Directory -Force "$stage\$name" | Out-Null
Get-ChildItem $Out | Where-Object { $_.Name -notin @('game', 'private', 'cache', 'shadercache', 'saves', 'logs', 'screenshots', 'mods', 'achievements', 'recompdata', 'asura.ini') } |
    Copy-Item -Destination "$stage\$name" -Recurse
Compress-Archive -Path "$stage\$name" -DestinationPath $zip -CompressionLevel Optimal
Remove-Item -Recurse -Force $stage
$sha = (Get-FileHash -Algorithm SHA256 $zip).Hash.ToLower()
"$sha  $zipName" | Set-Content -Encoding ascii "$zip.sha256.txt"

$size = (Get-ChildItem $Out -Recurse -File | Where-Object { $_.FullName -notmatch '\\(game|private|cache|shadercache|saves|logs|screenshots|mods|achievements|recompdata)\\' } | Measure-Object Length -Sum).Sum
"Version $Version, commit $commit"
"Folder: $Out ($([math]::Round($size / 1MB)) MB)"
"Zip:    $zip ($([math]::Round((Get-Item $zip).Length / 1MB)) MB)"
"SHA-256 $sha"
if (-not $SignThumbprint) { "Not signed: some antivirus engines give new unsigned programs a generic verdict (-SignThumbprint signs them)" }

# Antivirus check before publishing (beta 3 drew 8 of 58 VirusTotal engines, generic machine-learning verdicts, as unsigned programs with no
# version information): every program must carry its version information, and Microsoft Defender scans the folder and the zip. Then upload
# the zip to https://www.virustotal.com before posting it; any engine still flagging it can be sent a false-positive report (Bitdefender's
# engine is behind ALYac, Emsisoft, GData, VIPRE and Arcabit: https://www.bitdefender.com/consumer/support/answer/29358/).
foreach ($e in 'asura.exe', 'asura_launcher.exe', 'asura_setup.exe') {
    $vi = (Get-Item "$Out\$e").VersionInfo
    if (-not $NoBuild -and ($vi.ProductVersion -ne $Version -or -not $vi.FileDescription)) { throw "$e has no version information for $Version (version.rc)" }
}
$mp = "$env:ProgramFiles\Windows Defender\MpCmdRun.exe"
if (Test-Path $mp) {
    foreach ($target in $Out, $zip) {
        $r = & $mp -Scan -ScanType 3 -File $target -DisableRemediation 2>&1 | Out-String
        # exit code 2 is both "threat found" and "could not scan" (Defender is off when another antivirus program is installed)
        if ($LASTEXITCODE -eq 0) { "Defender: $target clean" }
        elseif ($r -match 'Failed with hr|disabled') { Write-Warning "NOT SCANNED by Defender (it is off on this PC): scan $target with another program before publishing" }
        else { throw "Microsoft Defender flagged ${target}:`n$r" }
    }
} else { "Defender's MpCmdRun.exe not found: scan the zip yourself before publishing" }
