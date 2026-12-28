# Asura's Wrath recomp: working notes

Title 43430817, TU applied (execution info version 0x105). Unreal Engine 3 (`BCGame-Xbox360-Shipping.pe`), SDK 2.0.20871.

## Layout

| Path | Contents |
|---|---|
| `gamefiles\` | User's originals (ISO, DLC in `43430817\00000002`, title update in `Cache`). Read only. |
| `private\default.xex` | From the ISO (`tools\xdvdfs.py`) |
| `private\default.xexp` | From the TU package (`tools\stfs.py`) |
| `private\default_patched.xex` | TU applied, decrypted, uncompressed (made by XenonRecomp) |
| `private\image.bin` | Flat memory image at 0x82000000 (`tools\xexinfo.py`) |
| `private\imports*.txt` | Import records; `imports_named.txt` marks each as impl / bcr2-stub / NEW against the BCR2 host |
| `game\disc\` | Disc data (`BCGame\CookedXbox360`, `BCGame\Movies`, ...), 6.1 GB |
| `game\dlc\<package>\` | The five DLC packages unpacked (data only, no code) |
| `config\asura.toml` | XenonRecomp config |
| `config\switch_tables.toml` | 101 jump tables from `tools\jumptables.py` |
| `ppc\` | Generated C++ (208 files, 52,376 functions) |
| `recomp_check\` | Compile check: `build.cmd` builds `asura_ppc.lib` |

DLC packages: 78E95E38 = Episode Pack: Part IV (DLCBIGEXPAND), 8A6811EC = Episode 11.5 (DLC120), 981ED336 = Lost Episode 1 (DLCCOLLABO01), E2AFB00E = Episode 15.5 (DLC170), F56F8734 = Lost Episode 2 (DLCCOLLABO02).

## Regenerating

```
cd C:\dev\asura\config
C:\dev\XenonRecomp\out\XenonRecomp\XenonRecomp.exe asura.toml C:\dev\XenonRecomp\XenonUtils\ppc_context.h
```

Python is `C:\Users\deuce\AppData\Local\Programs\Python\Python313\python.exe` (run tools with `-I`).

## Image

- Code: `.text` 82220000-82E3D2D4, `BINK` 82E3D400-82E50868, `RADCODE` 82E50A00-82E514AC. Entry 82B75160.
- Register helpers: savegprlr_14 82B58EE0, restgprlr_14 82B58F30, savefpr_14 82B597A0, restfpr_14 82B597EC, savevmx_14 82B598A0, restvmx_14 82B59B38, savevmx_64 82B59934, restvmx_64 82B59BCC.
- 37,915 `.pdata` entries; TLS has 64 slots, no TLS data. Default stack 256 KB.

## Things found

- XenonAnalyse finds no jump tables: this compiler orders `lis, rlwinm, addi, lwzx`. `tools\jumptables.py` tracks registers instead: 74 absolute, 13 byte-offset, 14 halfword-offset tables (two inline tables with no bound check nearby, sized by reading entries).
- 17 `lbz`-indexed `bctr`s go through tables at 8323A9E8..8323E9E8 in `.data`: filled at run time (UnrealScript `GNatives`-style dispatch). They must stay indirect calls.
- SEH: 48 `__try` functions have an 8-byte header (handler 82E3C8C4 + scope table) in front of their `.pdata` start. XenonRecomp's gap scan decoded it as code and split the functions, which broke branches from `__except` funclets back into their parents. Skipped through `invalid_instructions`. Exceptions themselves are still not supported; the funclets are dead code unless something raises.
- Added to XenonRecomp (shared with BCR2, additive): vpkuhus(128), vpkuwus(128), vctuxs/vcfpuxws128, vsubshs, stbux, dcbst, mulhd, mulhdu, vpkd3d128 type 3 (float16_2).

## Imports

288 functions + 13 variables. Against the BCR2 host: 134 implemented, 111 imported by BCR2 but stubbed there, 43 new (mutants, NtSuspendThread, NtWriteFileGather, XexLoadImage/XexGetModuleSection, XAudio ducker, XNet QoS, XMsg async IO, launch data, more Xam UI). Static libs include XAUDIO2, XMP, D3D9LTCG, XHV2, Bink.

## Host (started 2026-11-09)

`host\` is a new runtime written for this game, porting the kernel logic of the BCR2 host (`C:\dev\bcr2\host\imports.cpp`) without its game-specific debugging. Build with `host\build.cmd` (clang-cl + Ninja, all of `ppc\` compiled into `asura.exe`, about 2 minutes on 24 cores from clean, seconds for host-only changes). It loads `private\image.bin` and `private\default_patched.xex` and the unpacked game from `game\` (folder found next to or above the exe, or `ASURA_ROOT`).

| File | Contents |
|---|---|
| `main.cpp` | guest memory (4 GB, physical windows aliased), image and function table, imports, XEX header and loader entry, crash report |
| `kernel.cpp` | imports, memory arenas, dispatcher objects and waits, APCs, threads, TLS, time, XEX module calls, thread monitor |
| `kfile.cpp` / `kstring.cpp` | file system (disc, DLC, saves, symbolic links) / strings and the printf family |
| `xam.cpp` | input (XInput, `ASURA_AUTOINPUT`), profile, content (saves, DLC), enumerators, notifications, UI stubs, XMsg, net stubs |
| `gpu.cpp` | command processor: Vd* calls, ring, PM4 interpreter (fences, memory writes, waits, interrupts, swaps), 60 Hz vblank; hands registers and packets to the renderer |
| `xenos.cpp` | the D3D11 Xenos renderer, copied from BCR2 by `tools\port_renderer.py` (switches renamed `ASURA_*`, guest reads through `gpu_phys_to_host`); keep it close to BCR2's so they can merge |
| `xenos_glue.cpp`, `gpu.h`, `kbm.h`, `paths.h`, `shaderpack.*` | what the renderer expects from its host (BCR2's settings, keyboard and data paths, stubbed or mapped) |
| `audio.cpp` | null XAudio driver (client called every 5.33 ms, output discarded), XMA contexts allocated but not decoded |
| `hooks.cpp` | overrides of game functions (the UE3 fatal-error handler is logged) |

Run: `host\build\asura.exe --log` (log in `logs\`; `ASURA_LOGFILE` names another file). Debug switches: `ASURA_STRICT` (stop at the first unimplemented import), `ASURA_WATCH=addr,...` (words printed by the 10 s thread monitor), `ASURA_CRASHDUMP=addr,len`, `ASURA_AUTOINPUT`, `ASURA_CMDLINE` (UE3 command line), `ASURA_NOAUDIO`.

State at the end of the first host session (null GPU): boots through the logos (Capcom, CyberConnect2, UE3, SpeedTree) to the title screen's background movie (`TitleMenu_Bg00.bik`) and runs at a steady 30 frames per second, with nothing drawn (null GPU) and no sound.

### Bugs found while booting (each was a hang or crash)

- Address ranges carry meaning: UE3's allocator sends pointers below 0x40000000 and from 0xE0000000 to its large-block path. 4K-page virtual memory comes from 0x00100000-0x3FFFFFFF, 64K pages (MEM_LARGE_PAGES) from 0x40000000; physical blocks are returned in the window their page size implies.
- `NtQueryVirtualMemory` must end the region at the allocation's end. Windows merges neighbouring committed blocks, and UE3's realloc grew a block in place over its neighbour (a corrupted string map).
- `memset` (0x82B594C0) was cut short at its first `bdzlr` by XenonRecomp, as in BCR2: fixed with a whole-function entry in `config\asura.toml`. `tools\trunc.py` finds such functions (strip the `+`/`-` branch hints).
- The 0xE0000000 window is 0x1000 ahead: virtual E0000000+x is physical x+0x1000, and the GPU writes D3D's fence (read at E0012000) to physical 0x13000. Views can't be shifted by 4K, so E0 blocks get a spare page and the GPU translates their physical pages through a per-page table (`gpu_phys_to_host`). `MmGetPhysicalAddress` adds the 0x1000.
- I/O completion routines must queue as APCs and run at the thread's next alertable wait: XAPI's `ReadFileEx` path does `SleepEx(INFINITE, TRUE)` and waits for it. `KeDelayExecutionThread` with INT64_MIN is forever.
- `XMsgInProcessCall` results are HRESULTs: a positive Win32 code reads as success. Unknown messages (app 0xFC, 0x58004/0x58020/0x58046) now fail with 0x80070490; returning 0x490 made the game allocate an unwritten size (an "OOM 1074833184 bytes" fatal error).
- UE3's fatal errors end in `Sleep(INFINITE)`; the message goes nowhere unless `sub_8229BB28` is hooked (it is).
- `VdInitializeScalerCommandBuffer` takes its destination as the 11th argument (r1+0x64), with a dword limit at r1+0x6C.
- File information class 26 (sector of the file) is asked for every package; answered with a stable per-path number.
- Drives seen: `game:`/`D:` (disc), `UPDATE:` (title update data: empty here, `game\update`), `cache:` (utility drive, not mounted yet).

### Renderer (2026-11-09)

BCR2's renderer runs unchanged apart from the port script's edits. The boot sequence and the title screen ("PRESS START" over the background movie) draw correctly at 30 fps, 140-240 draws per frame. Frame captures: `ASURA_SHOTDIR=<dir>` with `ASURA_SHOTEVERY=<frames>`; `tools\bmp2png.py` makes PNGs or a contact sheet. Not yet checked: anything past the title screen, BCR2's precompiled-shader bundle (Asura's shaders compile on first use), VRR and display pacing (the 60 Hz tick here is free-running).

Fixed on the way:
- The swap packet must carry the front buffer's physical address (E0 window +0x1000): with the virtual one the present found no surface (flat purple frames).
- XAPI's heap: `MEM_RESERVE` must not commit, `NtQueryVirtualMemory` must report the run of pages in one state (not the whole allocation), and commits in a 64K-page range cover whole 64K pages. Each was an intermittent heap crash on a worker thread.
- WAIT_REG_MEM on memory now waits (up to 3 s), EVENT_WRITE_EXT is packet 0x5A with full-screen extents, and occlusion queries are answered by the renderer, as in BCR2.

### 3D colour (2026-11-10)

In-game 3D first came out solid green, then green-tinted. Three renderer fixes, each found from frame dumps:
- **10-bit EDRAM aliasing.** The scene renders as 2_10_10_10_FLOAT (7e3, host half floats) and the game rebinds the same EDRAM base as 2_10_10_10 / 10_10_10_10 to resolve the raw bits; a post shader decodes the 7e3 itself. `sync_color_alias()` carries the newest contents between those formats (re-encoding half floats to 7e3 bits and back, Xenia's conversion).
- **Colour grading table.** The tone-map pass ends in a lookup into a 16x16x16 table that the game draws as 16 slices of 16x16 (each padded to 32 rows) and samples with a 3D fetch (fetch constant: 2D, stacked). The translator had treated it as 2D and ignored blue. Shader 3D fetches of resolved surfaces now blend the two nearest slices (`tfp.w` depth, `tfi.z` slice stride).
- **Small targets above render scale 1.** The table's shader works from interpolated coordinates per guest pixel; at scale 2 host pixel centres sit a quarter guest pixel off, so the first row of each slice took the previous slice's padding (green = 255) and black came out bright green. For targets 256 pixels wide or less: the viewport uses a guest half pixel, the vertex nudge for upscaling is off, and interpolators and the pixel position are moved to the guest pixel's centre (`vpW.z`, along `ddx_fine`/`ddy_fine`).
- **Exponent biases and resolve conversion (dark, blurry picture; "missing" objects).** The post chain draws into a 16_16_16_16 target with colour exponent bias +5 (RB_COLOR_INFO bits 20-25), then copies it out twice: as 16_16_16_16_FLOAT (format 32, number 7), read back as format 29 (_EXPAND = 16-bit float, as in Xenia), and as 16_16_16_16 unorm (number 0) with copy exponent bias -5 (RB_COPY_DEST_INFO bits 16-21). The tone-map pass blends the sharp scene with that buffer using its alpha as the depth-of-field factor. The resolve used to copy host bits unchanged and neither bias was applied, so the factor came out about 1/64: nearly every pixel showed the dim blurred copy, which looked like a dark picture with objects missing. Now: the pixel shader applies the target's exponent bias, 16_16(_16_16) targets are half floats clamped to -32..32, resolves to the 16-bit formats (24-26, 30-32) make a surface of the destination's format and number type after scaling by the copy bias, and `texfix` decodes 16-bit data by what the surface holds (`tfi.w`: 1 unorm, 2 snorm, 3 float). Switches: `ASURA_NOEXPBIAS`, `ASURA_NORESOLVECONV`. Checked: logs\auto14 (before) and auto16 (after), frame 4500 of the shooting segment.
- Tone map (ps 0C21C8EC72734488) for reference: decodes the 7e3 scene itself as 1/8 of the standard value (c511.w = 8), lerps toward the blurred buffer (read x4) by its alpha, adds bloom (322x182, x4, weighted by c263), then pow(1/2.2) (c508.y) into the 16^3 colour table (identity on the grey axis in the dumps).

Checked with scripted input (episode 1 opening, logs\auto9, auto12): space, planet, explosions, the title card and the HUD in natural colours. The scripted loop stops at the first LS/RS prompt, which the game shows over a dimmed scene. The "green/black streaks at the right edge" from the pilot3 dumps don't appear in any screenshot or in the auto11/auto12 scene buffers; they were most likely from decoding the old raw dumps by hand. The frame dumper now decodes each format (half floats, 10-bit, 16-bit, two-channel) to a 0..1 picture. Known dumper quirk: the 8_8_8_8 final frame (334000) comes out with red and blue swapped.

Scripted input steps added for episode 1's prompts: `W` both triggers, `K` both sticks pushed down. Scripted input: `ASURA_AUTOINPUT="S.....A.....A.....A.....A.....A.....A.....|U.A....b..D.A..U.A..W.K.W.K."` with `ASURA_AUTOINPUTMS=1000` reaches the opening of episode 1 from the completed save, whatever state the "Start episode?" dialog is in. `ASURA_CMDLINE=BC-S000` (map name) is ignored; the front end loads anyway.

### Objects culled as occluded: E0 window alias (fixed 2026-11-10)

Missing geometry (distant targets, the Gohma popping out, distant cutscene characters, Asura in places, the planet's corruption layer) was UE3's occlusion culling. Found by tracing the decision: sub_8273D208 (per object, per view: distance limits, all infinite here), frustum test sub_822C3450, then sub_82748850 (occlusion history) which asks D3D's query GetData (sub_8299FAF8 via sub_828D1480) for the sample count; zero = occluded. GetData sums, per sample block, ZPass at +16/+20 minus the begin report at +48/+52, but it reaches the block through the C0000000 alias computed the console way: an E0000000 address x becomes C0000000 + x + 0x1000 (the E0 window is 0x1000 ahead of physical on the console). The host maps all windows at the same section offset (64K view alignment), so that read landed one page past the block, on zeros, and every occlusion-tested object was culled. `tools\patch_e0_alias.sh` (run after regenerating ppc\) turns the +0x1000 off at the 9 places where that conversion feeds a C0 pointer; the same idiom feeding GPU addresses (command buffers) is left alone. User check after the fix: "all the geometry is rendering".

Tools that found it (hooks.cpp, env-gated): `ASURA_CULLDUMP`, `ASURA_CULLWATCH` (write-protects a table and logs who sets an entry), `ASURA_DISTDUMP` (per-object distance, frustum, occlusion and GetData results); the profiling build (`cmake -DASURA_FUNCPROF=ON` in host\build_prof, `ASURA_FUNCPROF="first,last"` logs per-frame call counts of every game function; copy host\build\shadercache to build_prof first) to find functions whose counts change when an object disappears.

### Distant objects not drawn (fixed, see above; kept for the trail)

Models far from the camera are not drawn: shooting-segment targets, characters in long cutscene shots (appear after a cut to a closer shot), the Gohma in front of the flagship (frame ~6816 of the pilot7 replay), the corruption layer on the planet. Traced (logs\replay4): the Gohma's draws (vs 42F7DBF5, 1F5B1899, 1B63BD5A, 14617A51) are issued every frame until 6816 and not at all from 6818; no lower-LOD draw replaces them. So the game drops them itself. Not occlusion queries: every EVENT_WRITE_ZPD end report in those frames gets the fixed 1000 samples (`[zpd]` lines with a trace on, logs\replay6). Next: the game's CPU-side distance / draw-distance / LOD screen-size test, and the VMX instructions it uses (the Episode Menu's -128 matrix offset may be the same kind of bug).

Ruled out since (2026-11-10, later): VMX translations used in culling (vmsum3/4fp128, vcmpbfp with CR6, the record-form compares, unpack/pack, conversions, rounding, vsldoi, vupkd3d types 0 and 1 are the only ones used), scalar FP (fmadd family operand order and signs, fsel, conversions, estimates), the video mode (1280x720), physical allocation failures (none), host-replaced game functions (only the fatal-error hook), occlusion query byte order (`ASURA_OCCLUSIONBE` experiment: no change), PM4 predication (`ASURA_PREDLOG=1` counts draws predicated out: none), and draws dropped by the renderer (every draw is logged first). The Gohma is at full detail (constant index counts) until it vanishes; no lower LOD replaces it. Asura also fades out in the opening cinema (replay frames 2564 to 2570, translucent first) and is missing inside his flame aura in the shooting segment, close to the camera; a character pops out at pilot7 frame 8518. Separately, one area keeps the previous frames' image (nothing new drawn there): the "window" in one particular background, pilot7 frames 8250 to 8310 (the user: not a whole-screen issue). Lower priority than the culling.

### Broken small textures (fixed for explosion sprites, 2026-11-10)

Tiled textures whose fetch pitch is at least twice their width (64x32 DXT1 with pitch 128, 32x32 with pitch 128) hold the image at block (width, height) of the tile: decoding a raw tile (`ASURA_TEXDUMPMIPS` also saves `raw_*.bin` for 2:1 textures; `asura.exe --decode-dxt1 <file> <w> <h> <pitch> <tiled>`) showed a 64x32 image at texel (64, 32) and its small mips at the top left. get_texture now reads the base level from there (`ASURA_NOSUBRECT` turns it off). Explosion puffs and Gohma swarm glows draw correctly with it. Not derived from a known rule (Xenia's packing rule doesn't place it there), so other sizes may still be off. Ruled out on the way: stale E0 page marks (no texture is on an E0 page; `ASURA_TEXE0LOG`), mip addresses (always right after the base level). `ASURA_PHYSWATCH=<physical>` logs writes to a physical page through any window.

Distant ships glassy white, fading as they came closer: fixed by memexport (next section).

Update after memexport: every texture this rule touches now has its image at the origin and nothing at (width, height) (`ASURA_SUBRECTLOG=1` logs each with both counts), so the raw tiles above were textures caught mid-move. Always reading from (w, h) had removed Asura's flame aura in the shooting segment; the offset is now used only when (w, h) holds more data than the origin. Flames and round explosion puffs both check out (logs\flame3).

### Vertex streams split across ring buffers (fixed 2026-11-10)

One-frame flicker on faces, the Gohma torso and ships (wrong surface on the right shape, different frames every run): vb_alloc moves to the next of the vertex ring buffers when one fills, and a draw's streams were allocated one at a time. When the move fell between two streams, the draw bound the new buffer and read its earlier stream at the old offset from it. issue_draw now reserves room for all of a draw's streams first (vb_reserve). User check: "Flicker is gone".

### Debug aids added late 2026-11-10

- F9 (with --log) saves every frame, 105 before the press and 45 after (`ASURA_SHOTRINGAFTER`), plus draws_<frame>.txt: each draw's shaders, vertex stream, constant hashes and pixel texture addresses with content hashes. An input replay pauses its clock while a capture is saved, and hands the pad back when the recording ends.
- `ASURA_TEXFLIP=1`: one-frame texture swaps per draw, and draws present or missing for one frame (`[texflip]`, `[drawflip]`).
- `ASURA_MONSAMPLE=1`: samples guest thread stacks every 2 ms and logs where frames over 120 ms went (`[sample]`). Critical-section waits over 100 ms log how often others took the lock meanwhile (`[cs]`).
- `[texzero]` (on with --log): textures of 64x64 and up whose base level is all zero at upload. `ASURA_TEXDUMPONLY=addr,...` limits the texture dumps.

### Auto-QTE and test runs from the completed save (2026-11-10)

- `ASURA_SAVESEED=saves_complete\SAVEDATA.DAT` copies the user's completed save (extracted from the CON package `SAVEDATA.DAT` with tools\stfs.py; the copy in `saves\` had been rewritten by the game) over the installed one before the game reads it, so every test run starts the same. Use it for all test runs.
- `replays\complete_ep1.txt`: the user's run through all of episode 1 from that save (10,445 states, 19 min). Timed by wall clock, so it drifts late in the episode. `ASURA_INPUTPLAYUNTIL=ms` stops a replay there and hands over; `ASURA_INPUTCAPTURE=ms,...` triggers F9 captures at replay times (with `ASURA_SHOTRINGNOIMG=1` only the draw list is saved, `ASURA_SHOTRINGAFTER=n` shortens the wait).
- QTE prompts are UI draws (vs 4213EBD9) whose icon textures sit at fixed addresses in the UI package: B (01466000, 01496000, 014CA000, 014DA000, 014EE000), RT (01476000, 0147A000, 01482000, 014AE000, 014C2000), LT (014A6000, 014B6000), LS (01486000, 0148E000), RS (0148A000, 01492000), rotate arrows (01456000). Table kQteTex in xenos.cpp (address and content hash; LS and RS share a hash). The renderer publishes the prompt set each frame; `ASURA_AUTOQTE=1` makes xam.cpp add the answer: buttons tapped at 10 Hz (answers presses and mashing), triggers held, LS/RS pushed down, or circled counterclockwise with the rotate arrows. Checked (logs\aqte1): from 150 s of replay, the game ran through episode 1's QTE chain alone (LT+RT, LS+RS down, B, LS rotate, LS, two B mashes, RT) into the Augus cutscenes. Gameplay sections (shooting, fights) still need control. No A/X/Y prompts in episode 1, so those icons aren't in the table yet.

- Shorter test runs: `ASURA_SKIPMOVIES=AW_S000_A000.bik` serves episode 1's 18.2 s opening movie (the mountain and the logo) as one frame, like `ASURA_SKIPINTRO`'s logos (an empty movie is a fatal I/O error); `replays\complete_ep1_short.txt` is the episode 1 recording with every input after 32.2 s moved 18,167 ms earlier. Checked (logs\short1): every QTE comes 543 frames earlier and lasts the same, so the recorded answers still land.

### Speckle: 7e3 targets kept out-of-range values (fixed 2026-11-10)

Isolated bright (and some dark or coloured) single pixels on the planet at the start of episode 1 and over Asura in the shooting section. The scene's 2_10_10_10_FLOAT (7e3) colour targets are held as 16-bit float; the console's format can't hold more than 31.875, nor NaN or infinity (NaN becomes 0), but ours kept them, and bloom and tone mapping turned them into specks. The pixel shader epilogue now clamps colour target 0's output to 0..31.875 (NaN to 0, alpha 0..1) when that target is format 3 or 12 (flag in vpW.w; `ASURA_NO7E3CLAMP=1` to compare). Planet frames: 8 isolated bright pixels before, 1 after; Asura in the shooting section clean (logssura1 3800-3880). Note the per-pixel probe (`ASURA_PROBEQ`) only reads 8-bit targets, so it can't follow the scene passes.

### Afterimages: depth fast clear didn't clear the 7e3 scene target (fixed 2026-11-11)

The window behind Emperor Strada in episode 1 (short replay frames ~8200-8255) kept the previous shot and smeared the passing fleet into white trails. UE3 clears its scene colour target (base 2D0, format 3, 7e3) each frame through the depth-clear trick: a half-pitch 4x MSAA depth-only rectangle at the same EDRAM base, whose dword (here 0) lands in the colour bits too. fast_clear only cleared the 8-bit colour views (formats 0 and 1) at that base, so wherever no geometry drew (the sky through the window) the old picture stayed. It now clears every host colour target at that base and pitch: any format for a zero word, the 10-bit family decoded from the word otherwise (7e3 channels as floats), other formats left alone for non-zero words. `ASURA_FASTCLEAR8=1` restores the old behaviour. Checked (logs\win5): dark space with the fleet and the planet's embers, no trails. Found with `ASURA_DUMPFRAME`/`ASURA_DUMPCOUNT`/`ASURA_DUMPNOSURF` (per-draw trace with targets; summarised by render target). `ASURA_SHOTDIR` is now created if missing (a missing folder silently lost a capture).

The cut to Mithra right after: two frames (8232-8233 in win5, 8256-8257 in win3) draw no 3D scene at all (only the post-process and overlay passes), so they come out black; frame times stay at 33 ms. The same in every run, so a game-side decision; not yet known whether the console does it too.

A one-second freeze reported at this cut (frame 8275: 1047 ms, 89 texture uploads / 50 MB in one frame, ~960 ms of it in the draw path outside texture conversion) is intermittent: the user sees it in most single-instance runs, but one clean run had no stall there (worst frame 36.6 ms) and no 50 MB texture burst at the cut either. Suspect: the texture cache never frees host textures, so video memory fills over a session and a burst of new textures makes the driver page. `[vram]` lines (with each `[perf]`) show usage against the budget. `ASURA_DRAWPROF=1` now also prints a `[spikeprof]` phase breakdown for any single frame over 100 ms; `ASURA_SHOTFROM`/`ASURA_SHOTTO` limit `ASURA_SHOTEVERY` to a frame range.

### Graphics Options menu (2026-11-11)

A host-drawn menu (options.cpp) over the title screen and main menu, since the game's own menus are Scaleform movies (an in-menu version would mean patching the movie or its UnrealScript). Opens with the pad's Back/View button or F1 while a `TitleMenu_Bg*.bik` background movie is open (kfile.cpp `title_screen_active`); up/down, left/right, A, B/Back/Escape. While open the game gets a neutral pad (xam.cpp), and the press that closes it is held back until released. Rows: Internal Resolution (Auto or 1x-4x of 1280x720; read at launch, so "Restart to apply" relaunches the same command line), Vsync (live: Present interval 1), Gamma (50-150%, live, the present pass's `pow(col, 1/gamma)` from BCR2; lower is darker, for bright displays; `ASURA_GAMMA`). Saved to `asura.ini` in the data root (the repo root, C:\dev\asura\asura.ini, in the dev layout; keep it out of git); `ASURA_RESSCALE` / `ASURA_VSYNC` set by hand still win. Drawn with GDI text into a premultiplied RGBA panel uploaded only when it changes (xenos.cpp draw_options). `ASURA_OPTIONSTEST=1` opens it by itself once (checked: logs\opts1, frame 600).

Green picture at internal resolution 3x and 4x (2026-11-11, fixed): two causes, both in the colour grading table (16x512 target, pitch 80, resolved to 0AFD0000).
- 3x: the table's shader picks slice and row from interpolators moved to the guest pixel's centre (vpW.z); at the exact centre the first row of each slice sat on the boundary with the previous slice's padding (green 255), and at 3x it fell on the padding side, so dark colours graded to green. The snap now lands 0.02 guest pixel past the centre.
- 4x: rt_size gives that target 8192 rows, a 32768-row viewport at 4x, past D3D11's 32767 limit, and the table came out nearly empty. Target heights are now capped at 16384 / scale guest rows (the host texture was already capped at 16384 rows, so nothing reachable before is lost).
Checked with the short replay, frames 1350-3000 every 150, at 2x, 3x and 4x (logs\green2, green3b, green4b): no green.

Colour banding growing with internal resolution (2026-11-11, fixed): the table surface is stored at render scale, so each of its 16x16 grid cells is a scale x scale block of equal texels and the hardware filter only blended across the one-texel seam between blocks (flat for half of each cell at 2x, two thirds at 3x): the grading came out in steps. Stacked fetches of resolved surfaces now filter on the fetch's own grid (`gridlerp` in the shader header: four texel centres, the console's weights), then blend the two slices as before. `ASURA_LUTHW=1` for the old hardware filter. Checked: nebula backdrop at 3x, brightened 4x (logs\green3b frame 1650 vs band3 2100): the flat patches with hard edges are gone; 2x unchanged otherwise (logs\band2).

Open (2026-11-11): grey haze around background ships and remaining banding, waiting on a console/Xenia reference from the user. Frame 2100 of the short replay at 3x (logs\haze3, final as fleet_3x_ours.png): the scene before tone mapping (0B700000) is crisp; the haze comes in at the tone map, which mixes in the half-resolution blurred copy (0B130000) by its alpha, the depth-of-field amount. That alpha (`ASURA_DUMPALPHA=1` dumps it as grey; logs\haze3a) is ~0.9 on the foreground and ~0.3 on everything far away, ships and space alike. Either the game's own look or a mis-decoded factor; compare before changing. Banding: the colour table steps are fixed; a final-pass dither option is the fallback if the rest matches the console.

### 60 fps mode and FPS counter (2026-11-11)

The game holds itself to 30 fps with two caps, and both must go:
- UE3's frame limiter: `MaxSmoothedFrameRate=30` (with `bSmoothFrameRate=TRUE`) in the console sections of the engine config (`Xbox360-BCEngine.ini` inside `Coalesced_*.bin`, UTF-16, each key then its value as its own string; the PC sections say 62). kfile.cpp reads every such "30" as "60" (`ASURA_FPS60=1`; `[fps]` log line, 4 values in Coalesced_INT.bin). The file on disk is unchanged.
- Presenting every second vblank. gpu.cpp's vblank thread runs at `ASURA_VBLANKHZ` (default 60); 120 lets it present at 60.
Either alone stays at 30 (the vblank at 120 Hz alone: still 30 swaps a second). With both: 60 fps, p50 16.7 ms (logs\fps60c), 56-60 in the heaviest cutscenes at 1x. Game time follows real time: with the wall-clock input replay, the QTE prompts came at 1.96x the 30 fps frame numbers (8107/8350/11332 against 4141/4264/5797) and were all answered, through the shooting section. Not yet checked: movies (Bink) and the rest of the episode by eye.
Graphics Options: Frame Rate 30/60 (ini `fps`, sets both switches; restart to apply) and Show FPS (ini `showfps`, `ASURA_SHOWFPS=1`): `gpu_fps_text` in a small box in the top-left corner (options.cpp fps_picture, xenos.cpp draw_overlay, shared with the menu panel). `ASURA_OPTIONSTEST` now also ignores real pad and key input (a pad on the desk closed the menu in a test run).

### 24 fps mode: G-Sync / FreeSync or 2:3 pulldown (2026-11-12; removed from the menu 2026-11-14)

Removed at the user's request (not worth it without motion blur): the Vsync row is back to Off / On / On (FreeSync / G-Sync), an ini `fps = 24` now runs at 30, and the two `test_24fps_*.cmd` launchers are gone. The engine path below is still there behind `ASURA_FPS=24` for experiments.

`ASURA_FPS=24` (or Frame Rate in Options): the engine config's MaxSmoothedFrameRate 30 reads as 24 (kfile.cpp patches the two UTF-16 digits; `ASURA_FPS=60` and `ASURA_FPS60=1` still give 60), and the vblank runs at 48 Hz (the game presents every second vblank). Game time follows real time: Tick's DeltaTime is 0x3D2AAACB (1/24 s), a Matinee track advances 0.04167 s a frame, and the episode's area loads land at the same wall-clock times as at 30 fps (logs\fps24a, fps24c, fps30b). The 30 fps episode 1 replay doesn't play back at 24: the opening's in-engine "ASURA'S WRATH / PRESS START" card came at a slightly different moment, so the recorded Start press was missed and the run waited about 80 s there. This is a replay timing quirk, not a speed problem.

Chosen in the Options menu's Vsync row, which reads Off, On, "24 fps (FreeSync / G-Sync recommended)" or "24 fps (2:3 pulldown)". The 24 fps choices save ini `fps = 24` plus `pulldown = 0/1` and need a restart; Frame Rate then shows "24 fps (set by Vsync)" (greyed) until Vsync goes back to Off or On, which restores the earlier 30 or 60. Test launchers in the repo root, double-click: `test_24fps_freesync.cmd` and `test_24fps_pulldown.cmd` (clear any ASURA_* variables, set the mode and the FPS counter, override asura.ini for that run only). Two ways to show it:
- **G-Sync / FreeSync** (`pulldown = 0`, sets `ASURA_VRR=1`): each frame is presented as soon as it's ready with tearing allowed (the VRR path from BCR2), and the display refreshes when the frame arrives (24 Hz, or 48/72 Hz with the driver's low-framerate compensation). Without a VRR display the picture tears; the menu says so whenever this is chosen. Checked: steady 24.0 fps, 41.67 ms a frame (minimized run, so not seen on a VRR screen yet).
- **2:3 pulldown** (`pulldown = 1`, `ASURA_PULLDOWN=1`), as DVD players show 24 fps film on a 60 Hz TV: each frame is presented with vsync for 3, then 2, then 3 refreshes (Present sync interval). The cadence comes from the display's rate (`pulldown_interval` in xenos.cpp): 2.5 refreshes a frame at 60 Hz (3, 2), 3 at 72 Hz, 2 or 4 at 48/96 Hz (even, no judder), 2 with an occasional 3 at 50 Hz. Displays over about 100 Hz (120, 144) can't be paced this way, since D3D allows 1-4 refreshes per Present. They fall back to one refresh per frame, and the log says to choose 60 Hz. To keep the game's frames in step with the display, the game's vblank follows the display: 48 x Hz / round(Hz), first from Windows' figure (47.952 Hz for 59.94), then from the rate measured over the run (gpu.cpp vblank thread, `gpu_pulldown_vblank_hz`). Checked on this machine's 59.952 Hz display (logs\pulldown3, visible window): 750 refreshes for every 300 frames, nothing discarded after start-up, vblank settled at 47.962 Hz, Present-to-scanout steady at about 25.5 ms (no drift). No tearing; the usual film judder of 2:3.

Why 30 fps can't be "pulled down" the same way: pulldown only helps when the content rate divides into the display rate unevenly but steadily (24 into 60). 30 fps on a 60 Hz display is already an even 2:2 with vsync. On a 24 Hz-only display, 30 fps would have to drop one frame in five (5:4), which judders worse than running the game at 24. So the game's own 24 fps mode is the right base for both options.

### Per-object noise (2026-11-11)

Planet (episode 1 opening): fixed. Signed textures were read as unsigned and turned signed in texfix after filtering; bytes 7F (+1) and 80 (-1) are neighbours in unsigned order, so filtering across zero gave values near -1 (sparkle on clouds). Formats with an SNORM twin (R8, R8G8, R8G8B8A8, BC4, BC5) are now created typeless, and a fetch reading every channel signed binds the SNORM view (`[snorm]` log lines; `ASURA_NOSNORM=1` for the old way). Checked: logs\noise3 vs snorm1, frame 1770.

Bronze figure and bronze ship in the shooting section (short replay ~8790-9150): FIXED. Cause: texture fetch opcode 19, getWeights (the bilinear weights a fetch at that position would use), was not translated; the translator logged "unhandled fetch opcode 19" and emitted nothing. UE3's shadow projection (ps ED6BB71B465780A5) blends its nine point-sampled shadow-map taps with those weights, so it blended with whatever the registers held: per-pixel speckle wherever a surface shadowed itself. Now emitted as frac(texel position - 0.5) per axis on the fetch's own grid (tfi), with the instruction's offsets. Checked at 1x: logs\noise1x frame 8730 (before) vs weights1 frame 8940 (after), clean armour; no unhandled fetch opcodes left in the log. Found with `ASURA_DBGPSAT` (below): everything up to the comparisons was smooth, the noise came in with the weights.
`ASURA_DBGPSAT="<ps hash>@<marker>#<k>:<float4 expr>"` stops a pixel shader after the k-th body line containing <marker> and outputs <expr> (see the shader with `ASURA_SHADERDUMP`).
The trail, kept for the record (logs\bronze2, tint1, noz1, noshadow1, pcf1, smap1):
- The figure is ps 6038B5EB5A3D0277 (vs 95D2DD604874AD1A), after a depth pre-pass (vs 51038CE0FC71D810); arms ps DEA836E87AFA6260.
- Painted a flat colour with depth test off (`ASURA_TINTPS`, `ASURA_NOZPS`) it is still speckled: the noise comes from a later pass.
- It is UE3's modulated shadow projection, ps ED6BB71B465780A5 (a 36-vertex light volume with stencil, then this pass, blended over the scene). Forcing it to white (`ASURA_DBGPS=ED6BB71B465780A5:float4(1,1,1,1)`) gives clean bronze.
- Its PCF result (r0.z, `float4(r0.zzz,1)`) is itself speckled. Inputs: scene depth copy 0B35A000 (fmt 23, D24FS8 source) and shadow map 0BE31000 (fmt 22, D24S8 at EDRAM 5A0, 1120x688 atlas, nine point-sampled taps); both look smooth when dumped (`ASURA_DUMPRESOLVE=BE31000` writes the surface after every resolve into it in the traced frame).
- Ruled out: render scale (still noisy at `ASURA_RESSCALE=1`), 32-bit float depth buffers (`ASURA_DEPTH32=1`, experiment, off by default), polygon offset (the game sets none here), point-sample snapping to one host texel per guest texel (tried and removed), precise vertex shaders, Xenos 0*x=0 multiplies, loop-shader mip sampling.
- Resolved by the getWeights fix above.

Also made this session, kept as console behaviour: Xenos multiplies (0 times anything is 0: MUL, MAD, DP2/3/4, scalar MUL/MUL_PREV; `ASURA_IEEEMUL=1` for plain products), precise vertex-shader temporaries (`ASURA_VSIMPRECISE=1`), normal sampling in pixel shaders with loops (level-0 copy compiled if the compiler refuses; `ASURA_LOOPLOD0=1`), polygon offset from the faces a draw keeps (front or back registers; `ASURA_POLYFRONTONLY=1`). Test-run switches: `ASURA_MUTE=1` (silent, device still paces the game), `ASURA_MINIMIZED=1`, `ASURA_SHOTFROM`/`ASURA_SHOTTO`; `[texmip]` lines now show sign, swizzle and exponent bias; `[vram]` lines with each `[perf]`.

### Crowd lighting pops: fast clear wiped the whole shadow atlas (fixed 2026-11-11)

In episode 1's Shinkoku crowd scene ("Faithful people of Shinkoku! Offer your prayers!"), the rim light and shadows on the kneeling people switched on and off from one frame to the next, a different person each frame. Xenia shows them steady. UE3 renders every shadow caster's depth map into one atlas (EDRAM base 5A0, pitch 1120, up to 1088x672), resolves it to 0BE31000, then draws the projections (ps 9DA2268CD4E16980 / 0BB34C109B105A7C) that read their own tile. Before each caster it fast-clears only that caster's tile: a depth rectangle, at full pitch and again at half pitch with 4x MSAA. `fast_clear` cleared the whole host depth target, so each clear erased the tiles of the casters drawn before it, and only the last caster's shadow map survived. The draw order changes every frame, so the survivor changed too. `fast_clear` now reads the rectangle's three vertices (screen positions; the vertex count gives the stride), clips them to the scissor, scales them by the samples per pixel (2 for 4x) and the render scale, and clears only that part. Depth and stencil are cleared by a scissored blit whose depth comes from the viewport, colour targets at the same base by ClearView with the rect. Rectangles covering the whole target still take the old path. `ASURA_FASTCLEARWHOLE=1` restores the whole-target clear. Checked (logs\popF against popR, frames 7427-7430): every person casts a ground shadow, and the rim light stays put. Confirmed fixed by the user (2026-11-11).

Not the cause, for the trail: in the light pass, the first character's two meshes get the previous pass's c265 (`ASURA_CONSTWATCH=265` with a trace logs every type-0 write to it). That shader (1031109746444590) never reads c265, and the next shader to read it gets the right value. `ASURA_CONSTLOG="<ps hash>:<from>-<to>"` logs c256-c285 for each draw of one pixel shader. Also ruled out: words changed in an indirect buffer after a WAIT_REG_MEM (none in 89,500 waits), and the light pass draw count (it changes smoothly as the camera pans).

### QTE skip for Story Mode (2026-11-11)

`ASURA_QTESKIP=1`: every QTE succeeds at once; no prompt is drawn and the judge never sees it. QTEs are Kismet actions, `BCSeqAct_InputDivergence` (vtable 821BED08, native update sub_82981178). Activated fires its "Input Start" output; the native update then sends the script event Update each frame (UObject::ProcessEvent sub_82260F60, called from 82981250). The first Update registers the buttons with the judge (GetButtonIndex) and opens the prompt (BCGFxMovieButton); when the input is met, Update fires "Success", clears bit 0x10000000 and sets 0x20000000 | 0x01000000 (done) in the flags word at +0xC4. The native update then ends the action (Deactivated, StopShowButtonAll), and BCSeqAct_SynchronicCount counts it. The skip (host\uescript.cpp, qte_skip) replaces that Update: it fires "Success" and sets the flags. Outputs: TArray at +0x78, 0x2C-byte entries {Links, LinkDesc FString at +0x0C, bits at +0x18, top bit = impulse}: "Success", "Filure" (sic), "Input Start". Inputs: TArray at +0x6C. Checked (logs\qskip1, qskip2): 7 QTEs up to frame 11,000 skipped, the renderer's prompt detection never fired, and the story reaches the same scenes. Not yet heard: whether any QTE sound plays (runs are muted).

The BURST prompt in the shooting sections (RT at a full Mantra gauge; episode 1 frames ~13,920 and ~28,865) is not a QTE action: a Kismet ModifyMantraGauge fills the gauge and the HUD draws "BURST" with the RT icon until the player presses RT. With `ASURA_QTESKIP`, xam.cpp answers it from the prompt icons (RT held), and the renderer leaves out its draws: any draw sampling a prompt icon (kQteTex) and, after one in the same frame, the BURST pieces. Those textures move between runs, so in skip mode icons match by hash alone, and after an icon the frame's fmt-20 textures of 128x128, 512x128 (the BURST lettering) and 1024x1024 (the flash) are dropped too (logs\burst4-8). An instant Success shortened cinematics that expect the input window (the B mash at ~12,776 left a ~3 s near-static shot; logs\hold_skip vs hold_auto), so the skip now waits first; see the next paragraph.

Wait before Success (2026-11-12): each QTE stores its time limit in seconds at +0xDC when it has one (0 otherwise; a no-input QTE with 0.866 there ended after 26 frames at 30 fps) and the presses needed at +0x118 (1, or 15/30 for mashes). The skip waits half the limit (0.73 s assumed when unset, measured on one QTE), or 0.12 s a press for a mash (the auto-answer's pace, capped at half the limit), without running the script Update, so no prompt opens. The wait is real time summed between the action's own Updates (each gap capped at 0.1 s; a gap over 2 s, such as a pause, restarts it), so it does not depend on the frame rate. `ASURA_QTESKIPWAIT=<scale>` scales it (0: at once). The mash now plays as with real input (logs\hold_wait1). An input replay's clock is paused for each wait so recorded gameplay input stays in line. With the waits, episode 1 shows 21 QTE successes instead of 35: with instant success some QTE actions were activated twice. The replay complete_ep1_short.txt is not reliable past ~27,600 (gameplay needing input) either way: hold_skip (instant) stalled there too, while qskip3 got through to the second BURST at 28,865. `ASURA_QTETRACE=1` logs each QTE action's changed fields per Update and the outputs it fires.

Success flags (2026-11-12): a real success leaves +0xC4 at 2C800000 (from 18800000): 0x10000000 cleared, 0x20000000, 0x04000000 and 0x00800000 set, but not the "done" bit 0x01000000. The native update sets that itself after its end-of-QTE work (vtable+400/+404, sub_82980ED8, which walks the scene's actors; StopShowButtonAll is sent on this path). The skip first set 0x01000000 directly, which skipped that work: effects started by the cinematic after the QTE stayed frozen and the cinematic held (the fire splatter after the B mash at ~12,730 never finished, so Asura's next line never came; the arm effect in a later dual-stick QTE). It now sets the flags as a real success does (logs\holds_fix: BCEmitter_9/10 finish as in normal play). The skip matches any action whose script Update is sent by this native update (caller 82981250), not only the BCSeqAct_InputDivergence vtable, so subclasses are covered. With the skip on, a "[qte] frame N: prompt mask" line for anything but RT (BURST) means a prompt the skip did not catch.

BURST left to the player (2026-11-12, the user's call: BURST can also come up in gameplay): the RT answer and the hiding of the BURST prompt now need `ASURA_BURSTAUTO=1`; `ASURA_QTESKIP` alone leaves the prompt on screen for the player. replays\complete_ep1_qteskip.txt (the user's episode 1 run with the skip on, which pressed RT for both BURSTs) needs `ASURA_QTESKIP=1 ASURA_BURSTAUTO=1` to play back.

Debug aids (host\uescript.cpp): `ASURA_SCRIPTLOG="first,last"` logs every script event sent from native code ([script] lines: object, class, event, parameters, caller), `ASURA_SCRIPTLOGFILTER=<text>` narrows it, `ASURA_SCRIPTDUMP=<class>` dumps such objects before and after each event with their arrays and reachable strings ([sdump]). Names come from UE3's name table, found by scanning for the "None" entry; it moves while the game boots, so the logger finds it on first use.

### Story Mode: invincibility and the menu option (2026-11-12, not yet verified in combat)

UE3 reflection in this build (found with `ASURA_CLASSDUMP=<class>[,<class>...]`, which dumps a class and walks its field lists): UField::Next +0x3C, UStruct::SuperField +0x40, Children +0x44, UProperty::Offset +0x54, UBoolProperty::BitMask +0x5C. `ue_field_offset(class, name)` in uescript.cpp looks a property up by name. The player is `BCPawn_Player_asr` (also `BCPawn_Player`): Pawn.Health +0x2D8 and HealthMax +0x2DC (1500/1500 in episode 1), Controller +0x1E4. BCPlayerController.bGodMode +0x1D8. BCPawnBase also has `DefaultInvincible`, `InvincibleFlag`/`InvincibleFlagTime`, `bIsLifeless`, `PreHealth`, and functions `TakeDamageDead`, `SetHealthVal`, `OnModifyHealth`, `InGodMode`, which are other places to look if the simple approach falls short.

`ASURA_INVINCIBLE=1`: at every script event the player pawn gets (Tick each frame, before and after), Health goes back to HealthMax, and the controller's bGodMode is set (UE3 checks Pawn.InGodMode in its damage path; not yet known whether BC's own TakeDamage does). `ASURA_HEALTHLOG=1` logs the player's Health whenever it changes. Untested against damage: episode 1 can't reach a death or fail state, so it needs a combat episode. Risk: a single hit that kills at once, before the next event, would still kill unless bGodMode covers it.

Menu: the host menu (options.cpp) is now "Options", with Story Mode (On / Off / Custom) and its two pieces, Invincibility and Automatic QTEs, as separate rows. They apply at once and are saved to asura.ini as `invincible` and `qteskip`. `ASURA_INVINCIBLE` / `ASURA_QTESKIP` set by hand still win. `story_set` / `story_invincible` / `story_qteskip` in uescript.cpp hold the live switches. BURST (`ASURA_BURSTAUTO`) stays separate and off.

### Font and texture mods (2026-11-12)

The in-game text is a bitmap font. Scaleform draws it with vs 156EA286C90F5C9D / ps 836B362DD0B3F7C5 from pre-rendered glyph pages: the main one is a 256x256 DXT5 (fmt 20) texture with white colour and the glyphs (about 30 px tall, a serif face: ASCII, a few accented letters, and a second size of A D F H I L O) in alpha. It sat at 01126000, uploaded at frame 54. Its content hash is `BB81A09190EE5BE6`. Every line of it is magnified from those 30 px, so it blurs at any internal resolution. The episode description text and "Difficulty NORMAL" come from other pages, not yet identified (dump at the Episode Menu and look for more DXT5 pages with alpha-only glyphs). Large decorative UI shapes (the Episode Menu petal frame) are vector meshes and stay sharp.

Mechanism (xenos.cpp, "texture mods"): every uploaded texture gets a 64-bit hash of its whole host-side picture (untiled, swapped, all of the base level, size folded in). It is the same in every run wherever the texture sits (checked across runs), and unlike the sampled `range_hash` it tells the LS and RS icons apart.
- `ASURA_MODDUMP=1` writes each distinct texture once to `mods\dump\<hash>_f<fmt>_<w>x<h>.png` (RGBA, DXT1-5; R8/BC4 as grey, R8G8/BC5 as red/green; Bink movie planes skipped). `ASURA_MODDUMP=256x256,128x128` keeps only those sizes. Episode 1 gives about 1,200 files. Alpha-only textures look white in a viewer: look at their alpha.
- `mods\textures\**\<hash>*.png` replaces that texture (the name only has to start with the 16 hex digits). Any size with the same aspect ratio: mips are generated, and the draw's coordinate scaling keeps the game's size, so a 4x picture is simply 4x the detail. Checked (logs\modtest1): a 1024x1024 red-tinted copy of the font page turned the menu's white text red and drew at full size.
- Button Labels: `assets\prompts\playstation\` and `assets\prompts\switch\` are searched first when that set is chosen (`gpu_button_set` 2/3). The QTE icons (kQteTex, 128x128 DXT5) and the menu legend icons (A OK, B Back) can be swapped there by hash, made from the Kenney pack. A set change applies to textures uploaded after it.
- `ASURA_UITEXLOG=1` logs each distinct texture (and resolved surface) a draw samples, with its shaders: how the font was found. `mods\` is in .gitignore (dumps are game data).

A higher-resolution font therefore needs a 1024x1024 (or 2048x2048) page with each glyph drawn in exactly the same normalised rectangle as the original. Either redraw the same layout from a similar serif font, or upscale the alpha with a good upscaler. A matching open font would let a tool rasterise it at 4x into the measured glyph boxes.

### Test launchers and video recording (2026-11-12)

Double-click launchers in the repo root (each clears ASURA_* first; settings apply to that run only, asura.ini is untouched):
- `record_test.cmd`: completed save, logos skipped, 30 fps, Story Mode on (invincibility and automatic QTEs, BURST manual), `ASURA_HEALTHLOG=1`, `ASURA_SYNCLOG=1`. Pad input goes to `replays\rec_<date>_<time>.txt`, the log to `logs\rec_<date>_<time>.log`. F9 captures work (--log).
- `record_test_video.cmd`: the same, plus every frame to `logs\rec_<date>_<time>.mp4`.
- `test_24fps_freesync.cmd`, `test_24fps_pulldown.cmd`: see "24 fps mode".
Recorded replays only reproduce scripted stretches: in fights the enemies act differently, so a replay drifts once gameplay starts (the user, episode 2).

`ASURA_VIDEO=<file.mp4>` (host\video.cpp): every presented frame, H.264 through Windows' Media Foundation sink writer (hardware encoder when available, nothing to download), at the game's frame rate. Each frame is timed by its index, so the video plays at game speed. The render thread copies the back buffer into one of three staging textures and reads it back two frames later (never waits on the GPU). An encoder thread converts the 10-bit back buffer to 8-bit BGRA and encodes. If it falls 90 frames behind, frames are left out and counted in the log.
- Sidecar `<file>.mp4.frames.txt`: `video_frame game_frame input_ms`, so a video time leads to the game frame (logs, [sync]) and the input clock (replay files).
- Files roll over every 5 minutes (`_2.mp4`, `_3.mp4` ...; video frame numbers restart, game frames run on), so a crash loses at most the open file. An MP4 only becomes playable when it is closed, so `video_finish()` runs on every exit path: the window's close button, HalReturnToFirmware, RtlRaiseException, KeBugCheck, the options restart. Killing the process loses the open file.
- Bit rate 12 Mbit/s at 1280x720, scaled by area, at most 40 (`ASURA_VIDEOMBPS` to set it). The size is the back buffer's (window size); a size change starts a new file.
- Checked (a 67 s run): 2,012 frames, 68 MB (about 1 MB/s, so about 1.2 GB for a 20-minute episode), correct colours, frame pacing unchanged (p99 36 ms at 30 fps).
- Frames out of a video: `thirdparty\ffmpeg\bin\ffmpeg.exe -i <file.mp4> -vf "select=eq(n\,1800)" -frames:v 1 out.png`.

### Invincibility in episode 2 (2026-11-12)

The user's episode 2 run (logs\ep2_rec.log, replays\ep2_rec.txt; recording made with Story Mode on) and two replays of it (logs\ep2rep1 with invincibility, ep2rep_noinv / ep2rep_hp2 without) found:
- The first fight shows no life meter and can't be lost. The player is hit (BCPawn.LastDamageInfo changes: damage 40, 20) but Health stays 1500 of 1500 even without invincibility. So it proves nothing either way; the test needs an episode with a life meter (the user says a different episode).
- Bool properties keep their bit mask at UBoolProperty +0x64, not +0x5C. With the wrong offset bGodMode was never set in the user's run; fixed (logs\ep2rep1: "bGodMode set", mask 40000000).
- Other places damage may be scaled, for when Pawn.Health turns out not to be the meter: BCPawn.TakeDamageRates / CauseDamageRates (BCKeyData_Float objects: per-situation rates), InvincibleFlag / InvincibleFlagTime (BCKeyData objects), DefaultInvincible.
- ASURA_SYNCLOG's first version dumped the PlayerInput object's properties at every button change (the hook macro is shared with the PlayerInput natives), costing 100+ ms each, about 100 dumps per 300 frames in fights. That was the "severe performance drops in gameplay" in the user's run. Now only the Synchronic natives dump. `ASURA_HEALTHLOG=2` adds the player's full property dump every 300 frames (diagnostics only: a hitch each time).

The one Synchronic QTE in episode 2 (frame 10,728 of that run, during the second fight): IsInputOk turned true, the user pressed Y 22 frames (0.73 s) later. Track properties: StartTime 1.1, EndTime 0.8, RankTimeA 0.1, RankTimeB 0.3, RankTimeC 0.5, RankTimeOver 0.1, RankHitA 1, RankHitB 0.6, RankHitC 0.3, SynchronicType 0, AchieveCount 1, Tracks {1} (the button is probably in there; the dump now prints short arrays' elements). A replay can't reach it (the fight before it plays out differently).

### 4K performance (2026-11-21/22)

The user saw large drops at 4K. Measured on this machine (RTX 5070, 1440p display), episode 1 replay to the fleet zoom-out:
- Internal resolution alone is not it: 1x and 3x (3840x2160, what Auto picks at 4K) both hold 30 fps with the same CPU time per frame (logs\perf4k_1 / perf4k_3).
- The GPU: the device now goes on the first adapter in DXGI's high-performance order and logs the list (`[gfx] adapter`); this machine has Intel graphics too. `ASURA_ADAPTER=<n>` picks another. The exe exports NvOptimusEnablement / AmdPowerXpressRequestHighPerformance.
- `ASURA_GPUPROF=1` logs timestamp-query time per render-target change, resolve and present every 300 frames ([gpuprof]). It measures elapsed GPU time, which includes waiting: at 30 fps every frame reads ~33 ms. Useful only when the GPU is the limit.
- `ASURA_BACKBUFFER=<w>x<h>` renders the output at that size whatever the window (the compositor scales it), to measure a 4K output here. With a 3840x2160 output at 3x, the F9 capture ring that `--log` turns on took the process to 9.4 GB private memory against 4.3 GB without it (logs\bb4k_3_ring, bb4k_3_noring): 150 staging copies of the back buffer (33 MB each at 4K) plus a full-size GPU copy every frame. Every test launcher uses --log, so the user's 4K test runs carried this.
- Fix: above 1920x1080 the ring scales each frame to fit 1920x1080 before keeping it (its own bilinear pass; `ASURA_SHOTRINGFULL=1` keeps full size). F9 still saves 150 frames.
- Bug in that (found 2026-12-03, logs\play_20261202_205422, episodes 1-6): the ring rebuilt its textures only when the kept size changed. A 2332x1312 window and 2560x1440 fullscreen both keep 1920x1080, so after the switch the full-size copy was the old size, CopyResource between sizes did nothing, and all 34 captures (5,100 frames) were the same black frame from the switch. Now an output size change rebuilds it too (tested by resizing the window mid-run).
- Captures are PNGs now (F9 ring, ASURA_SHOTDIR shots, hitch pictures; WIC on the writer thread, 24-bit): about 1-1.5 MB a frame against 8 MB BMPs (14.7 MB at 1440p). Each F9 save still stalls its frame about 0.5 s; play_report.ps1 lists those hitches (capture=1) as "F9 / picture saving" instead of game thread.
- Same session, GPU: 4x internal resolution with 8x MSAA averaged 18-31 ms of GPU a frame. Episode 1 needs about 4 MSAA resolves and 2 fills a frame; later episodes 9-10 and 5-7, at 7-11 ms for the resolves alone (each covers the whole 720-row twin). Most of the 422 slow 5-second windows were GPU-bound for this reason.
- MSAA passes cheaper (2026-12-03): a resolve or fill covers only where the newer copy differs (the twin's draws' scissors, or the single-sample writes since they were last the same), and depth copies only the stencil bits the game may have set (Rt::stBits: draw write masks, clear values; 9 passes became 1-3). Clears now go to both copies in every state. `ASURA_MSAAFULL=1` restores the whole-target, all-bits passes. A/B on complete_ep1_short.txt at 4x / 8x, 6 minutes each (logs\msab_full, msab_opt): GPU 24.1 -> 19.6 ms a frame on average, 43 -> 52 fps; depth resolves 2.15 -> 1.74 ms. The areas rarely help (nearly every pass covers the whole screen); the stencil bits do. 4x with 8x still misses 60 fps in the space battle (scene draws themselves, ~15 ms).
- Story Mode's combat prompts (Y medallion, B) are matched by content hash alone now: in episodes 3-6 the same icons were loaded at other addresses (014D0000 / 014CE000 for the medallion, table 014D2000), so the address-and-hash match never fired and every in-combat prompt went unanswered (the user's episodes 1-6 run, logs\play_20261202_205422, F9 draw lists). Trigger and stick icons stay address-bound (RT is also the player's BURST prompt; LS / RS share a hash). Not yet checked in play.
Output Resolution (Options row, ini `outres`, `ASURA_OUTRES=<height>`): Native, 720, 1080, 1440 or 2160. In fullscreen (borderless, Alt+Enter) the back buffer is that tall with the display's shape and the compositor scales it up; in a window the window's size is used. Internal Resolution "Auto" covers the chosen output instead of the display (1080p output: 2x). Live.

Also: Skip Splash Screens (Options row, ini `skipintro`, the same as `ASURA_SKIPINTRO`; from the next start). `--dumptextures` on the command line = `ASURA_MODDUMP=1` (every texture once to mods\dump, for HD replacements in mods\textures). The exe is now a windowed program (/SUBSYSTEM:WINDOWS): no console window opens; started from a terminal it attaches to it, and `ASURA_CONSOLE=1` opens one.

### Performance in the user's episode 3 run (2026-11-13)

The run was at 30 fps, 2560x1440 window, with video recording on. Over 300 frames: p99 36 ms throughout. The spikes:
- frame 5011, 2.1 s: an F9 capture ("saved the previous 150 images in 2.1 s"), expected while it saves.
- frame 1158, 650 ms: a level load.
- frames 2799 and 12140, about 0.5 s each: first-time shader compiles (18 and 16 new shaders); recorded in the manifest, precompiled from then on.
Frame pacing felt uneven: the display reported an average 56.6 Hz refresh (no discarded frames, present-to-scanout negative), so it is running variable refresh (G-Sync / FreeSync) with plain vsync. Each frame then shows the moment it is presented, and the few milliseconds of render-time variation reach the screen.

Even pacing for VRR displays (2026-11-13): Vsync "On (FreeSync / G-Sync)" in Options (ini `vsync = 2`, sets `ASURA_VRR=1`; restart, since the swap chain allows tearing from creation). In BCR2's VRR present path a frame is held to a fixed time after the game's tick, but this host has no tick (`gpu_note_tick` is never called), so that path presented at once. Now, with no tick, frames are released on an even cadence: one game frame period apart (two vblanks: `gpu_frame_period_ms` in gpu.cpp, 33.3 ms at 30 fps, 16.7 at 60, 41.7 at 24, pulldown changes included), the same clock the game runs on, so they can't drift. A frame ready more than 0.5 ms after its slot is shown at once and the cadence moves to it, so the slot settles just after the slowest recent frame and the rest wait for it. The slot is never more than one period ahead of the frame (the first version ran ahead during loading, when the game presents faster than 30 fps, and froze the start-up). Checked (logs\vrrpace2, visible window, 30 fps): present-to-present p1 33.2, p50 33.3, p99 33.6 ms, against p99 36-37 in the user's run. This machine's window ran at a fixed 59.95 Hz, so a few frames were discarded by the compositor. On a VRR display in fullscreen each evenly spaced present becomes an evenly spaced refresh; the user still has to see it there. The 24 fps FreeSync / G-Sync choice uses the same path (41.7 ms cadence).

### User test findings, episodes 4-8 (2026-11-14; videos and logs in logs\rec_*)

Video times map to game frames through each `<video>.mp4.frames.txt` (video frame = seconds x 30). Episodes: 4 = rec_20261113_185833, 5 = rec_20261113_230159, 7 = rec_20261114_092535, 8 = rec_20261114_103357.

Story Mode:
- [ ] "Shut Wyzen Up" prompt is passed by the QTE skip; the user wants it left to the player (ep 4 _2.mp4 4:28 = frame ~17,040, QTE at 17,100; ep 5 3:38 = frame 6,540, QTE at 6,573). Both have no stored time limit and 1 press.
- [ ] Synchronic QTEs still show the shrinking ring and the grade (Good/Excellent) (ep 5 2:56 = frame 5,280; syncauto pressed at 5,326).
- [ ] In-combat "tug of war" QTEs (a life-bar-style meter that scrolls in from the top) are not caught: mash B (ep 5 3:45 = frame 6,750, prompt 6,707-7,090; _2.mp4 1:52 = frame 12,360, prompt 12,367-12,656) and rotate LS (_3.mp4 1:29 = frame 20,670, prompt 20,677-21,085). No BURST follows the success. Hide the meter too.
- [ ] In-combat QTE prompts can still be failed (ep 4).
- [ ] Tutorial prompt shows when it shouldn't (ep 5 2:03).
- [x] Invincibility works (ep 4); QTEs there passed with no prompt or sound.

Gameplay:
- [ ] Scripted sequence broke: Wyzen's hand passed through Asura, then no movement until A was pressed a few times (ep 5 2:30).

Rendering:
- [x] Broken shadows, like episode 1's praying people before the fast-clear fix: ep 4 0:37; ep 7 monsters at the opening; ep 8 _3.mp4 0:50-0:55, 1:30-1:34 (block-shaped shadow bottom left), 1:42-1:46, 2:33-2:41, 2:55-2:57, 3:38-3:42, 4:44; ep 8 3:19. Fixed (2026-11-15, see "Shadow atlas: two-rectangle tile clears"); confirmed by the user. Ep 4 0:37 (Asura): not a renderer fault as far as can be measured, see the same section.
- [ ] Enemies cast no shadows until the camera cuts to Asura (ep 4 3:26).
- [~] Delays after camera cuts before objects or lighting appear: ep 5 _2.mp4 2:25 (planet bottom right), _3.mp4 0:07 (Wyzen); ep 6 several early on (maybe shader compiles); ep 7 _4.mp4 2:17-2:19 (background, then the rest of the rock); ep 8 3:17 (flower lighting), 3:35, _3.mp4 3:13. Cause found for most (2026-11-15): first-time shader compiles, see "Pop-in after cuts: first-time shader compiles". Fixed for both shader kinds 2026-11-16 (pixel-shader warm-up, generic vertex shaders); needs the user's check in play. Ep 8 3:17 and 3:35 had no left-out draws: still open.
- [ ] Ground glitch in the background (ep 8 _3.mp4 1:19-1:21). PARKED (user, 2026-11-17): shadow flicker on the mountain in the overhead city shot; Xenia shows it too, hardware does not. Findings in "Episode 8 checks".
- [x] Persistent frame-pacing jitter in scrolling scenes, even with G-Sync active. Fixed-refresh vsync fixed 2026-11-17 (see "Frame pacing: vblank locked to the display"); G-Sync run rec_20261117_193303 measured clean (presents 33.0-33.8 ms, nothing discarded, game DeltaTime 33.33 ms) and the user reports it smooth.
- [x] Anti-aliasing and texture filtering options (2026-11-17): Options rows "Anti-aliasing" (Off / FXAA / FXAA high, ini `aa`, `ASURA_AA`) and "Texture Filtering" (as the game sets it / bilinear / trilinear / anisotropic 2x-16x, ini `texfilter`, `ASURA_TEXFILTER`), both live. The renderer side (FXAA in the present pass, the filtering override for textures the game already filters, leaving point-sampled and depth textures) came with the BCR2 renderer; only the menu was missing. Checked on episode 4 frames 1,110 and 1,700 (logsa0 vs aa1): smoother edges, sharper far ground. The Vsync row now shows the mode in use when ASURA_VRR / ASURA_VSYNC were set by hand.

Audio:
- [ ] Citizens' voice lines repeat and overlap as if stuck in a loop, too loud (ep 4 0:50-2:00; ep 8). Investigated 2026-11-15, not yet found: see "Sound: citizens' voices (open)".
- [ ] Music too loud relative to voices (ep 8).

Options and UI:
- [ ] Remove the 24 fps and 24 fps pulldown modes (no motion blur to make them worthwhile).
- [ ] Dump textures and UI to a subfolder for HD replacements (partly there: `ASURA_MODDUMP`, `mods\textures`).
- [x] Button labels: Xbox / PlayStation / Switch (2026-11-18). Options row "Button Labels" (ini `buttons` = 0 / 2 / 3, `ASURA_BUTTONS`); applies to textures loaded after the change. Replacements are built from the player's own textures by tools\make_prompts.ps1 from tools\prompts_map.txt (hashes as ASURA_MODDUMP names them) into assets\prompts\<set>\ (out of git: made from game art) and swapped by hash (xenos.cpp mods_texture). In-game prompts (QTEs, BURST): the game's icon is kept and only its label replaced (PlayStation shapes / L1 R1 L2 R2; Switch letters swapped by position, L R ZL ZR); 16 icons from episodes 1, 4 and 8 so far. Menus: one 256x128 glyph atlas (D6A5C18A385CCEE8) that already holds the game's own PlayStation glyphs (from the PS3 version) below the Xbox ones: the PlayStation set copies them up; the Switch set is drawn on those shapes. Checked: episode 1 LS prompt shows "L" (logsp1), Episode Menu legends in both sets (logs\mb2, mb3). Icons from episodes not yet dumped still show Xbox labels: dump them (ASURA_MODDUMP) and add a line to prompts_map.txt.
- [x] "Exit Game" option (2026-11-30): QUIT GAME, a fifth row on the main menu below EXTRAS (see "QUIT GAME on the main menu").

Resolved: the planet noise (user, 2026-11-14).

More findings, episodes 9-12 (user, 2026-11-15). Episodes: 9 = rec_20261114_142141, 10 = rec_20261115_154808, 11 = rec_20261115_162855 / rec_20261115_163928, 12 = rec_20261115_170806.

Rendering:
- [ ] Wide shot of bodies: no shadows (ep 9 1:05). Replayed (logs\e9t, frame 1,960): the game renders 4 shadow casters there (the characters in the middle) and none for the bodies, so it is the game's choice (UE3 drops per-object shadows by on-screen size and its shadow settings), not a renderer drop. Could be changed only through the engine's shadow settings (an ini or memory tweak), not yet tried.
- [ ] Shadow issue with citizens again (ep 12 _2.mp4 0:30-0:44).
- [x] Render delay on the crowds in front of the fleet (ep 9 1:59). A first-time shader compile (3 draws left out at frames 3,576-3,577); covered by the warm-up and generic vertex shaders (2026-11-16).
- [ ] Asura falling through the atmosphere disappears one frame before the cut (ep 9 _5.mp4 0:51).
- [ ] Ep 13 (user, 2026-11-18): near the end, a character shown on a screen during a conversation vanishes and reappears (culled and back).
- [ ] Ep 14: flickering on a ship; F9 captures in hostuild\_debug_capture (f9_2784 / f9_1583, logs
ec_20261118_122344 / 123448).
- [x] Ep 13 mash B slow and ep 14 LS-up/RS-down QTE softlock, BURST answered by itself: record_test_dump.cmd set ASURA_AUTOQTE=0, which still turned the automatic answers on; their forced presses fought the player's (B held half the time, both sticks pushed down). "0" now means off (2026-11-18).
- [x] Texture glitch in an eye (ep 11 rec_20261115_163928_3.mp4 0:21-0:28). Fixed by the resolve-surface change (user, 2026-11-16). Part of the eye is solid green, what a Bink plane of zeros gives after YUV conversion; the rest shows a video-like reflection. Possibly the same stale-surface bug as the title movie (fixed 2026-11-16); the replay falls out of step before it (logs\e11r), so the user should look again.
- [x] After "Return to Main Menu", the title menu's background video is offset (ep 10 4:12). Fixed 2026-11-16, see "Resolves that start inside an older surface".

Story Mode (paused behind graphics and audio, but two are blockers):
- [x] BLOCKER: the hot springs choice (Drink / Chug / Splash / Stand up) can't be answered with the QTE skip on: the buttons aren't read (ep 10 2:43). The choice must be left to the player. Fixed 2026-11-15, checked in the replay (see "Story Mode blockers, episodes 10 and 11" below).
- [ ] BLOCKER: rotate-LS-clockwise tug of war gets stuck and the game softlocks (ep 11 _2.mp4 3:41). The user suggests building it up automatically and silently until the RT BURST prompt. Changed 2026-11-15 (turns clockwise now, RT BURST shown and left to the player). User test (rec_20261115_183431_2.mp4 0:52-1:00): no longer stuck, but the empty gauge bars showed throughout, the burning bar and half the ornament at the end, and the mash sound played. Reworked the same day: the meter is filled directly with nothing pressed, and everything of the gauge is hidden (see "Story Mode blockers, episodes 10 and 11"); checked on episode 5's tug of war, the user to check episode 11.
- [ ] Tug of war (all of them): meter, burn effect and press sounds gone in Story Mode (episode 5 replay, logs\st5k); the user to confirm in episode 11.
- [x] "Shut Augus Up" should not pass automatically (ep 11 0:51). It did not match the Wyzen rule; the rule is now "no time limit and every button hidden", which both match. Checked in the replay (logs\st11d: prompt shown at frame 1,551).
- [ ] Mash B QTE missed by the automatic success (ep 9).
- [ ] Episode 11.5 (DLC: FMV with QTEs overlaid): automation works; hide the life and BURST meters if possible. Its end credits can't be skipped with Story Mode on (undecided whether they should be).

Story Mode work on these (2026-11-14/15, uncommitted when written; then paused: the user put graphics and audio first):
- "Shut Wyzen Up" left to the player: qte_skip passes on a QTE with TimeLimit 0, bUseFailureSE false and a non-zero second word of FinEventTrigger (0.5); only that QTE of episode 5's 16 matches (logs\ep5_qprops2, `ASURA_QTEPROPS=1` dumps each QTE's properties). Checked in a replay: prompt shown and answered (logs\ep5_run3). Not checked against episode 1's no-limit QTEs (that replay stalled before any QTE). Replaced 2026-11-15 by "no time limit, every button hidden" (see "Story Mode blockers, episodes 10 and 11").
- Name table: ue_name now checks each entry's stored index and finds the table again when it has moved (it moves at level loads; property names came out garbled before).
- Synchronic ring/grade in episode 5: not seen in a replay with the current build (logs\ep5_run4, frames 5,322-5,334); the user's run predated the InHUD hiding. Needs the user's confirmation.
- Tug of war = `BCSeqAct_AnimFadeByButtonRep` (CheckActivate sent each frame from 82982600; BCAnim_FadeByButtonRep blends by presses). Story Mode marks it active (uescript.cpp story_mash_active / story_mash_recent), xam.cpp qte_apply presses its buttons from the judge, and xenos.cpp hides Scaleform textured draws (vs 4213EBD96F9DECE3 / ps DDFEE49D043D817B) of fmt 20 at 512x512, 512x256, 128x256, 1024x512, 2048x1024, 128x128, 64x64 during it and 45 frames after (logs\ep5_run8/9: meter and prompt gone). Left: the bar's burning effect at the end still shows (not the 2048x1024 sheet; trace one with `ASURA_DUMPONMASH=100`), the meter shows for a few frames before detection, and a faint untextured strip. The automatic presses were only tested together with ASURA_AUTOQTE (needed in that replay for the Wyzen prompt).
- Debug aids added: `ASURA_QTEPROPS`, `ASURA_MASHTEXLOG`, `ASURA_DUMPONMASH=<n>`, F8 writes `[mark] N at frame ...` to the log.

Story Mode blockers, episodes 10 and 11 (2026-11-15):
- Hot springs choice (episode 10, frame 4,889 of rec_20261115_154808): it is `BCSeqAct_ButtonDivergence` (a subclass run by the same native update), whose outputs are None, Assult, HeavyAssult, Jump, Shot (and R2 in the next one), with no "Success". qte_skip held its Update back for the usual wait, then found no Success, ran one Update and started a new wait, so the game read the pad one frame in twelve (the user's log: "has no Success output: left to run" every 12 frames). Now an action with no "Success" output is left to the player from the start (`[qteskip] ... left to the player (no Success output: ...)`). Checked (logs\st10a, the user's replay): the user's B (Drink) at frame 5,098 was read and the scene went on to the next choice.
- "Shut Augus Up" (episode 11 frame ~1,560): TimeLimit 0, but a failure sound and FinEventTrigger 0, so the Wyzen rule missed it. The property dump now names an array's struct fields: InputButtons is an array of BCButtonInfo {InputButton@0, ButtonName@4, IconType@C, pos@10, PosType@1C, bHidden@20 (80000000), Tag@24, bShow / bSuccess@2C} of 0x30 bytes. Both "Shut ... Up" prompts have bHidden set on every button (the game draws its own prompt for them); none of the other 18 QTEs dumped (episodes 5, 10, 11) has. The rule is now TimeLimit 0 and every button hidden. Checked: logs\st11d (Augus prompt on screen, see its video at 0:53), and episode 5 for Wyzen (logs\st5a).
- Rotate tug of war (episode 11, frame 15,645 of rec_20261115_162855): the judge's prompt list was empty, so Story Mode answered from the icons (LS + rotate) and turned both sticks counterclockwise, the direction of episode 1's code-37 QTE. The user's own replays turn clockwise in both rotate tug of wars (episode 5 frame ~20,700: 488 clockwise steps, 0 counterclockwise; episode 11 in rec_20261115_163928, frames 11,669 and 12,262, Story Mode off), and in the second the meter ends in an RT BURST (prompt mask 140 -> 160 -> 20). Now: in a tug of war the stick turns clockwise (`ASURA_MASHROT=cw|ccw` to force a way), RT is not pressed (unless ASURA_AUTOQTE / ASURA_BURSTAUTO), and from the first RT icon on the renderer stops hiding the tug of war, so the BURST prompt shows (`[qte] f=N tug of war: RT BURST prompt, shown and left to the player`). Not yet seen working: the replay drifts in the first fight (logs\st11a), so the user has to play to it. `ASURA_QTEPROPS=1` also dumps the tug of war's properties when it starts ("mash").
- Tug of war, second version (after the user's episode 11 test, rec_20261115_183431_2.mp4 0:52-1:00: unstuck, but the empty gauge bars stayed on screen, the burning bar and half the ornament showed at the end, and every automatic press played the mash sound). Found on episode 5's B tug of war (replays\rec_20261113_230159, frames ~7,160-7,500; logs\st5b-st5k):
  - The meter is the HUD's own gauge (the action has bNotSynchronizeMantraGauge false, AdditionalMantraAmount 0.02). Its pieces that still showed: the untextured bar fills (Scaleform vs EC0095A648FC30A5 / ps FA64B15F820AC3EA: the dark strip), 256x256 burn sheets (not in the size list), and the ornament burning away, drawn by a two-texture shader (vs 911E415726EAF644 / ps 87E53336364C051F). Now, while a tug of war runs (and 45 frames after), every Scaleform DXT5 picture is left out except font pages (`HostTex::white`: white wherever not transparent, worked out at upload, so subtitles stay), plus those untextured fills; the two-texture shader counts as UI. `ASURA_MASHTEXLOG=1` also logs each shader pair once outside and once during a tug of war (`[mashdraw]`).
  - The state is the blend node's `ParamForFade` (BCAnim_FadeByButtonRep, one per character): it starts at StartPoint 0.2, each press adds AdditionWeightByPush (0.08), it decays without presses, and the action succeeds when it reaches 2 (SuccessNodeIndex 2). The node's script (CalcParam, sent from 82947280 each frame) holds it at 1.992 unless a press takes it over. Now nothing is pressed (so no press sounds, and no stick direction to get right): before each CalcParam the value is raised 0.4 a second of real time (about 5 s, a player's pace), and once full, 2.0 is written again after the script. `ASURA_MASHPRESS=1` brings back the presses (xam.cpp, clockwise rotation). Checked (logs\st5k and its video and audio dump): the tug of war ends on its own (frames 7,161-7,250), the success cinematic plays, no meter, strip or flames, and the spectrogram's train of press clicks is gone. Tried and dropped: marking the button `bHidden` (no effect), leaving BCGFxMovieButton.OnGetPlayer unanswered (sounds stayed).


### Shadow atlas: two-rectangle tile clears (fixed 2026-11-15, confirmed by the user)

Every shadow caster renders into the atlas's top-left corner (EDRAM 5A0, pitch 1120), then is resolved to 0BE31000 and projected. Before each caster UE3 clears its tile, e.g. 138x74 for a 128x64 map with a 5-texel border: a 4x MSAA rectangle for the part aligned to EDRAM tiles (0-80 x 0-64) and a 1x rectangle list of two rectangles for the strips around it (80-138 x 0-74 and 0-80 x 64-74). `fast_clear` read only three vertices and took the vertex stride as words / 3, so for a six-vertex list it built one wrong rectangle out of vertices 0, 2 and 4, and the bottom strip (rows 64-69, inside the scissor) kept the previous caster's depth. Projected, that strip is a straight-edged shadow with no caster; which caster left it changes with the draw order, so shadows flicker. It now reads stride = words / vertex count and clears every rectangle (depth by a scissored draw per rectangle, colour by one ClearView with all of them). `ASURA_FASTCLEARFIRST=1` restores the old reading. Checked on episode 4's village crowd (replay rec_20261113_185833, frame 1700; logs\sh4o old vs sh4n new, atlas dumped after every caster with `ASURA_DUMPRESOLVE=BE31000`): 14 of 33 tile clears in that frame are two-rectangle lists; texels left in the strips the projections read: 756 before (the same 57 carried through three casters; 544 in one tile), 43 after (41 present in both runs, most likely the caster's own). Episode 8 (the bracket shape with no caster, citizens' shadows switching on and off) can't be replayed that far: the user should check it.

Episode 4 0:35-0:38 (Asura's shadow "detached and jumping", replay frames 1,050-1,170; logs\sh4a-sh4l): measured, and the renderer looks right.
- Asura's caster is the first tile of the frame (128x64, alpha-tested poncho, vs 4EF3FCE3 / ps 98ED91F6). His shadow map is the same from frame to frame (dumped 1110-1115).
- The projection (vs 31FCE094, ps ED6BB71B) rebuilds each pixel's position from scene depth (c257, c258), maps it to the atlas with c268-c271, compares against light-space depth with a soft edge of 1/60 (c261.z = 60) and nine taps weighted by getWeights. Painting where the projected position lands on a filled shadow-map texel (depth test ignored) gives a silhouette that touches his feet. A red/blue map-minus-scene depth view is consistent (lit on the light side, shadowed behind). Bands every 1/60 of shadow depth are a few pixels wide, so the soft edge is narrow. `ASURA_DEPTH32` changes nothing.
- The "jump" is the game's light: the light casting Asura's shadow (c259) moves from about (-1136, 599, 573) to (431, 1345, 343) in a single frame at 1143, as the cinematic hands over to gameplay, and the shadow swings from long-left to short-right in that frame. The same happens in every run.
- So no change was made for this one. If it still looks wrong to the user, a console or Xenia capture of the same moment is the reference needed.
- Debug recipes used: `ASURA_CONSTLOG=ED6BB71B465780A5:<from>-<to>` (projection constants per caster), `ASURA_DBGPSAT="ED6BB71B465780A5@r2.z=v.z;#1:float4(1.0+clamp((r4.x-r2.z)*60.0,0.0,6.0),1.0,1.0+clamp((r2.z-r4.x)*60.0,0.0,6.0),1.0)"` (red = lit, blue = shadowed, before the soft edge), `...@r0.w=t.x;#1:float4(r4.x<0.999?0.2:1.0,r4.x<0.999?0.2:1.0,1.0,1.0)` (where the projection reads a filled texel).

### Resolves that start inside an older surface (fixed 2026-11-16)

After "Return to Main Menu" from episode 10 (the hot springs), the title screen showed a frozen picture with the live background movie only in its lower right (replay rec_20261115_154808, frame ~7,860; logs\e10r, e10z, e10f). The movie itself was fine: guest memory held the live frame (`ASURA_MEMSAVE`), its texture uploaded every frame, and painting the movie shader red covered the whole screen. The frame is then resolved to C7BB000, which lies inside an older 1280x720 surface at C55F000 left from the title before the episode. The resolve code takes a destination inside an existing surface as a tile of it, so it wrote the new frame into the old surface at offset 0x25C000 (about row 483), and everything sampling C7BB000 got the old surface: the stale title picture with the live frame pasted in its lower right. A resolve is now a tile of an existing surface only if it fits inside it; one reaching past its end gets a surface of its own (`[gfx] resolve to X starts inside surface Y ... a new surface`; `ASURA_RESOLVEINOLD=1` for the old behaviour). Checked: the title movie fills the screen after returning (logs\e10f); the rule never fires in the episode 4 replay, and frame 1,110 there matches the previous build up to the usual drift.

### Episode 8 checks (2026-11-16)

The user's first episode 8 recording (replays\rec_20261114_103357) stays in step through its opening cutscenes, so these replay (logs\e8r, e8t, e8p):
- 3:35 (replay frame ~6,492): on the first frame of the wide shot after the cut, the girl beside Asura is missing and the rocks are still blurred by the previous close-up's depth of field; both are right one frame later. No draws left out, none predicated out, and her draws are simply not submitted in that frame (her shaders appear only in the next); the 16 occlusion queries there are light halos. So the cinematic applies the new shot's visibility and depth of field one tick after its camera cut: game logic, likely the same on the console. The same pattern may explain "Asura disappears one frame before the cut" (ep 9 _5.mp4 0:51) and Mithra in episode 2; not checked (out of replay reach).
- 3:17 (flower): the shadow that "appears late" grows in over about 10 frames from the top right in the shape of an approaching figure, the same in the replay: game content.
- _3.mp4 1:19-1:21 (ground flicker in the overhead city shot; the user's F9 capture is hostuild\_debug_capture9_19504, frames 19,404-19,444, areas: the central cross and the mountain at the right). Reached with the autopilot (below) and captured relative to the cutscene's package (`ASURA_SHOTAFTERFILE=STE_A0110-0111:70-105`; logsc0-ac4). It is shadows: with the shadow projections forced lit (`ASURA_DBGPS=0BB34C109B105A7C:float4(1,1,1,1)`, logsc3) the flicker goes; normal minus unlit shows shadow blobs jumping across the mountain from frame to frame for about a second, plus a strip lower right. Not depth precision (`ASURA_DEPTH32` the same, logsc1). The casters are the 19 figures riding the falling pods; each fills the whole atlas (no tile sharing) and their shadow maps barely change between frames (logsc4, atlas dumped after every caster). The casters sit far above the ground, so a small change in a pod's tumble or the light volume moves its shadow a long way; whether the console shows the same is not known. The user says it is steady on Xenia (2026-11-17), so it is ours. Narrowed down (logsc5-ac9, ad0; all autopilot runs captured relative to the cutscene):
- Each rider is drawn as: depth into the whole atlas, then a 36-vertex light volume (vs C18DB582, colour off, stencil: front faces incr-wrap / back faces decr-wrap on z pass, z GEQUAL with reversed depth), then the projection (ps 0BB34C109B105A7C, stencil NOTEQUAL 0), then a stencil clear.
- What jumps is the projection's coverage, i.e. the stencil marked by the light volumes: painting the projection black (`ASURA_DBGPS=0BB34C109B105A7C:float4(0,0,0,1)`) shows big black wedges on the mountain changing shape every frame, while the pods' own coverage stays steady.
- Not the cause: the rectangle-limited stencil clear (same with `ASURA_FASTCLEARWHOLE=1`), depth precision (same with `ASURA_DEPTH32=1`), the shadow maps (steady), the projection constants (smooth), the volume boxes themselves (`ASURA_DRAWVERTS=C18DB5823738BCAF` in a traced frame prints each box's 8 corners: each caster's box moves smoothly; frame 13,323 draws the casters in another order but every box keeps its own corners).
- Later (2026-11-17, logse0-ae2): clipping the volumes off (`ASURA_NOCLIPVS=C18DB582`, depth clamped) changes nothing, and the coverage is the same in every experiment, so the marked areas are probably what the console marks too. `ASURA_PROBE` now also reads 16-bit float targets (the scene's 7e3 target). Probe at (1180,300) on the mountain, frames +89..+92: the pixel is multiplied by the 19th projection of the frame each time, ~0.9994 (lit) in two frames and ~0.37 (dark) in the next two; with `ASURA_DEPTH32=1` exactly the same, so not depth precision. Projections 14-20 all read one shadow map (5 draws of one 23,988-index ship mesh: the fleet) with 7 different light matrices, all smooth between frames. Next: a probe over a longer stretch on a pixel that really toggles, and a Xenia frame of the same moment to compare where the fleet's shadows should land.
- Reference (user, 2026-11-17, "Screen Recording 2026-11-17 180620.mp4" at 6:15 in the repo root, not in git): Xenia shows the same flicker, less strongly; hardware does not. So it is something both emulators approximate.
- Occlusion queries: with the fake answers off (`ASURA_NOOCCLUSIONFAKE=1`) the game waits for ever at frame 57. `ASURA_OCCLUSION=1` (new, experimental) answers with real host counts: a D3D11 occlusion query from the game's begin report to its end report, divided by the render scale squared, read back at once (a GPU sync per query). The game runs normally with it (logse4, p50 33.4 ms, p99 36 ms over episode 8), and the traced city frame draws 5 shadow projections instead of 35, but the mountain patch still changes between frames: not the cause on its own. Not on by default (the per-query sync, and halos' visibility now depends on real counts: not yet checked).
- Left to check: the volume pass's depth test against the scene depth where the mountain is (which buffer and value the GEQUAL test reads at those pixels: the scene depth target may be a copy restored after a resolve), and whether the volume boxes cross the near plane (the camera is close to the pods; clipped front faces break z-pass counting).


Test autopilot (2026-11-16), for scenes a replay can't reach: `ASURA_AUTOPILOT=1` with `ASURA_INPUTPLAY` (and `ASURA_INPUTPLAYUNTIL` to stop the recording once the episode has started), `ASURA_QTESKIP=1`, `ASURA_BURSTAUTO=1`. After the recording it holds the left stick forward and taps B, Y every 1.2 s, X held half the time (rapid fire), LT every 3 s and RT every 2 s; the Burst (Mantra) gauge is kept full (uescript.cpp, BCPawn_Player.MantraGaugeVal = MantraGaugeValMax), and in this mode triggers asked for by a prompt are tapped, not held, so a BURST registers. Episode 8 plays from the recording's start to the results screen by itself (logsp8*.mp4). `ASURA_AUTOSKIP=<frame>` also taps Back once a second until that frame, to skip cinematics on the way (not yet tested). Fights take different times in each run, so frame numbers drift: `ASURA_SHOTAFTERFILE="<file name text>:<from>-<to>"` captures frames counted from the first open of that file (a cinematic's package, e.g. BC-S070_STE_A0110-0111), and `ASURA_DUMPFRAME=+<n>` traces frame n after it.
- Episode 12 _2.mp4 0:30-0:44 (citizens' shadows): its replay falls out of step in the menus; needs an F9 capture or a mark.

### Frame pacing: vblank locked to the display (2026-11-17)

Not a CPU or GPU cost problem: in the user's episode 8 run (logs
ec_20261116_185650, 19,507 frames) only 25 frames took over 40 ms, but Windows discarded 6.3% of the presented frames ([disp] lines: 1,240 of 19,800). The game's 60 Hz vblank interrupt came from a free-running timer (gpu.cpp vsync_thread), the display runs at 59.952 Hz, so the two drifted a refresh apart every ~20 s, and with frame times wobbling a millisecond or two around 33.3 ms, presents kept landing on the wrong side of a refresh: one discarded, the next repeated (judder).

Now, with vsync on a fixed-refresh display, the vblank thread waits for the display's real vblank (IDXGIOutput::WaitForVBlank) instead of the timer: one per game vblank at 50-61 Hz, two at 100-123 Hz. Other rates (144 Hz), VRR (`vsync = 2`), pulldown, `ASURA_VBLANKHZ` and `ASURA_FREEVBLANK=1` keep the timer, as does any tick whose wait fails or takes over 40 ms. The display rate comes from DWM (gpu_display_hz). Log: `[gpu] vblank follows the display (59.951 Hz, 1 per game vblank)`.

Checked (episode 4 replay, visible window, vsync on, 3,000 frames each; statistics need a visible window, minimized runs report nothing useful): discarded 188 (6.3%, logsb0, `ASURA_FREEVBLANK=1`) before, 18 (0.6%, logsb1) after; Present to scan-out steady at 31.7-31.9 ms per 300 frames, against 22-28 ms varying before (up to 35). The few left are in loading stretches.

### Pop-in after cuts: first-time shader compiles (2026-11-15)

A draw whose shaders aren't compiled yet waits at most 5 ms a frame (`ASURA_COMPILEWAIT`), then is left out until the compile finishes, unless 16 or more compiles are queued, when it waits (`ASURA_COMPILEBATCH`). Four of the six "delay after a camera cut" items match `[shader] frame=N left out K draws` lines in the user's logs exactly: ep 5 _2.mp4 2:25 (frame 13,353, 1 draw), _3.mp4 0:07 (18,241, 8 draws for 5 frames), ep 7 _4.mp4 2:17 (31,145, 14 draws tapering over 17 frames), ep 8 _3.mp4 3:13 (23,813, 6 draws). Ep 4 3:26 (enemies' shadows appear late) too: 8 draws left out at 6,224-6,231. Ep 8 3:17 and 3:35 show no left-out draws: something else. Each shader compiles once and is then in the manifest and the disk cache, so a second play-through is clean (the user's latest run, rec_20261115_104015: no left-out draws).

What changed:
- The `left out` line now says how many draws waited on their vertex shader and how many on their pixel shader.
- Pixel-shader warm-up (`start_ps_warmup`, xenos.cpp): at start, low-priority threads translate and compile all 18,273 pixel shaders in the shader index into the disk cache (about 4 minutes on 12 threads, once per build and render scale, stamp shadercache\pswarm.stamp; `ASURA_NOPSWARM=1` off, `ASURA_PSWARMTHREADS=n`). 751 of the 807 pixel shaders first seen in episodes 4-8 are unpatched with paramGen FFFFFFFF, so they are exactly what the warm-up compiles. Frame pacing during the warm-up was unchanged in a replay (p50 33.4, p99 ~36 ms). Three shaders fail with an internal fxc error ("argument pulled into unrelated predicate"), as they would at first use.
- Disk-cache writes go through a temporary file and a rename, so a reader never sees half a blob.

Measured (replay of ep 4 to frame ~3,300 with a cache holding only the warmed pixel shaders, `ASURA_NOPRECOMPILE=1 ASURA_NORECORD=1`; logs\pwRW): 1,561 left-out draw-frames, 1,517 of them waiting on a vertex shader, 299 on a pixel shader (a draw can wait on both). So vertex shaders are the larger cause, and a draw with a new vertex shader waits whether or not its pixel shader is ready. Vertex shaders can't be warmed the same way: the game patches about 21 words of each (its vertex fetches) for each mesh's vertex format. A cold-cache comparison run was not usable: with an empty cache the menus stall on compiles and the input replay falls out of step before the episode (logs\pwRC).

Can vertex shaders be compiled ahead like the pixel shaders? Not as they are translated now (analysed 2026-11-15 from shader_manifest.txt against the shader index; the index holds 1,227 vertex shaders, the manifest 235 of them in 867 variants, up to 42 per shader). The game patches each one at bind time in two ways: its vertex fetches (format, offset, stride, stream: the mesh's vertex layout) and its exports (output registers renumbered, e.g. C80F8005 -> C80F8003, and unused ones blanked to C8000000 00000000 02000000, to link with the pixel shader it is drawn with). A variant is therefore shader x vertex layout x paired pixel shader. Of the 434 variants first recorded in episodes 4-8, 259 belong to shaders seen before, but predicting them from patterns seen on other shaders found none (0 of 259). The way to precompile them would be a translator change: read fetch format/offset/stride and the export mapping from constants at draw time instead of baking the patched words into the HLSL, so one compiled shader per unpatched index shader serves every variant (all 1,227 could then be warmed). Sizeable, and the depth pre-pass and colour pass must keep producing identical depth (both would go through the same code).

Options considered for vertex shaders before the rework: wait for them (a short hitch the first time a scene is seen instead of pop-in: lower `ASURA_COMPILEBATCH` or raise `ASURA_COMPILEWAIT`), or compile a quick unoptimised version first and the optimised one in the background (risk: depth from an unoptimised shader could differ from its depth pre-pass partner and break EQUAL depth tests until the swap).
Generic vertex shaders (done 2026-11-16, the user chose this over waiting): `vs_variant` (xenos.cpp) finds the unpatched shader in the index (shaderindex_closest) and compiles it once as a generic shader (`build_vs_base`, Translator::dynVs). Its vertex fetches read stream slot, stride, offset, format, sign/int/no-zero/round flags, swizzle, exponent and destination register from `vsf[32]` (decoded by the HLSL helper `vfd`, the same arithmetic as the per-format code), and each interpolator export writes `oI[vsx[e]]` or is skipped when the game blanked it (`vsx[e] = -1`; the whole instruction is gated, so the previous-scalar register is untouched too). Each patched copy the game binds becomes a variant: `vs_extract` checks every word that differs from the base is one of those fields (anything else: the copy is compiled on its own, as before) and fills its constants, uploaded with the draw. Variants share the base's compiled shader (`run_sh`). The warm-up compiles all generic bases (vertex shaders first) along with the pixel shaders. `ASURA_STATICVS=1` restores per-copy compiles. `[vsgen]` lines count generic and own-compiled copies (the ~10 runtime shaders not in the game files are always compiled on their own).
- Offline: all 867 vertex-shader copies recorded in the manifest pass the check (scratchpad script mirroring the translator's walk).
- Episode 4 replay (logs\gv4a generic, gv4s `ASURA_STATICVS=1`, same build; the CS layout change made the static run's cached shaders stale, so it is effectively a first play): draws left out waiting on a compile: 0 with generic shaders (91 copies generic, 9 own), 1,569 draw-frames with per-copy shaders (all on vertex shaders). Pictures: generic frame 1,110 matches static frame 1,108 (the runs are two frames apart) with a mean difference of 0.15/255; the remaining differences are the edge of Asura's moving shadow and highlights on him; crowd and close-up frames look the same. Frame pacing the same (p50 33.4, p99 ~36 ms).

### Clears limited to their rectangles (2026-11-15)

Same class as the shadow-atlas bug, found by reading every path that turns a game clear into a host clear: the stencil-only rectangle clear (light-volume stencil) and the depth clear done with a resolve both cleared the whole host buffer. They now clear only the rectangles the game draws or resolves (`clear_rects`, `depth_clear_rects`; `ASURA_FASTCLEARWHOLE=1` restores whole-buffer clears). In episode 4 they cover the visible 1280x720 of a taller host buffer, so nothing changes there (frame 1,110 matches the previous build); they matter wherever the game clears part of a buffer it still uses.

### Sound: citizens' voices (open, 2026-11-15)

Episode 4 replay (rec_20261113_185833) to frame ~4,400 with `ASURA_XMALOG=1` (new: logs every XMA buffer started, hardware loop, kick, lock and clear with the frame number; [xmalog] lines) and `ASURA_AUDIODUMP` (logsu4a.log / au4a.wav):
- Only five XMA contexts exist in the whole run: ctx 0 the music (one 3,563-packet buffer from frame 1925), ctx 1 and 2 two looping ambiences (51 and 28 packets, loop count 254, restarting every ~3.8 s as they should), ctx 3 and 4 a few short sounds. No XMA sound starts between frames 1,500 and 1,925, and only a handful after. So the citizens' voices in 0:50-2:00 do not go through the host's XMA decoder: they are mixed by the game's own XAudio2 code (PCM or ADPCM sources), and the host only receives the finished 6-channel frame (`XAudioSubmitRenderDriverFrame`).
- The game mixes to L/R and LFE only (centre and surrounds are always 0); `XAudioGetSpeakerConfig` answers 0x00010001 as Xenia does.
- UnrealScript sees almost no sound events there (2 Kismet_ClientPlaySound, a few SeqAct_PlaySound; `ASURA_SCRIPTLOG=1400,3600`, logsu4b.log), so the voices are most likely Matinee sound-track keys of the cinematic, or crowd "walla" cues that loop by design.
- The dump's spectrogram gets steadily denser and louder from about 90 s (frame ~2,700) on, as if voices pile up. An envelope self-similarity search found repeats, but they can't be told apart from the music's own.
- Episode 8 lead (user's F8 marks at frames 11,362, 11,485, 12,992 in logs
ec_20261115_104015; replayed with `ASURA_XMALOG=1`, logsu8a.log / au8a.wav, 32 contexts in use there): the same short mono clip, buffer 0D029000 (10 packets, ~1 s, loop region 32-148516 bits, loop count 254), plays on contexts 3, 4, 6, 10 and 11 at once from frame ~11,000, each restarting every ~28 frames. Other clips there have loop count 0. Next: check whether the game later lowers the loop count (ExitLoop) or locks or clears those contexts, and whether the replay is still in step at the marks (screenshots in logsu8a). (A "start" line is also printed when a loop goes back to packet 0.)
- Fix tried (2026-11-17, xma.cpp): loop points are bit offsets that fall inside 2 KB packets, but packets were decoded whole, so the crowd loop (loop end 148,516 bits, inside packet 9 which runs to 163,872) played ~9% past its loop end on every pass, a repeated fragment, on several emitters at once. Now only the share of the loop-end packet's samples before the loop end is kept, and a loop start inside a packet drops the samples before it (`ASURA_XMALOOPFULL=1` for whole packets). Can't be judged from the log (each emitter plays at its own pitch, so loop periods differ by emitter: 28 frames in logsu8a, 44 in au8b); the user to listen in episode 4 (0:50-2:00) and episode 8.
- Next: the user marks a moment where a line repeats with F8 (writes `[mark] N at frame ...`), then the Matinee sound tracks (InterpTrackSound) and the AudioComponents playing at that frame can be logged, to see whether the same cue is restarted (time going backwards in a track, or an OnAudioFinished never sent) or is a looping cue that should be attenuated by distance.

### Open rendering issues seen in episode 2 (user, 2026-11-12)

- Shadows drawn in odd places, not attached to what casts them (gameplay). Suspects: the shadow-atlas tile a projection reads (see "Crowd lighting pops") or its light matrix.
- Blood looks brownish-maroon rather than bright red. The user will compare with hardware first.
- Near the end, a cut to Mithra in her cell shows her invisible for a moment before she pops in (streaming, LOD or culling at the cut; check whether the console does the same).
None captured yet: an F9 capture (with --log) at each would give the draw lists.

### Timed, graded QTEs ("Synchronic"): automatic in Story Mode (2026-11-13)

From the user's episode 3 run (logs\rec_20261113_134034: map BC-S020, its video, and replays\rec_20261113_134034.txt): one Synchronic track with three windows. Its `Tracks` entries are 0x18 bytes, {button, 1, start, end, 0, flags}: windows at matinee 2.3-3.3, 3.77-4.77 and 5.33-6.33 s, button 0 (the prompt shows Y), and the flags word 0x40000000 on the active window (0x80000000 after a hit). IsInputOk turns true at each window's start. Grades from the video: a press 0.77 s after IsInputOk was EXCELLENT, one at 0.47 s GREAT (RankTimeA 0.1 / RankTimeB 0.3 around the ring's close at about 0.8 s). The first window is a tutorial: a help popup pauses the game until A closes it.

With Story Mode's automatic QTEs on (`ASURA_QTESKIP` / the Options row), hooks.cpp `synchronic_auto` presses the active window's button for 0.1 s once 0.78 s of game time has passed since IsInputOk turned true (`ASURA_SYNCDELAY=<ms>` to change it). Game time is counted between the script's per-tick IsInputOk polls (gaps capped at 0.1 s), so the tutorial pause doesn't count; a wall-clock timer pressed during the pause and got no grade (logs\syncauto1, removed). The press goes through xam.cpp `input_press_at`. Button codes other than 0 (Y) are logged as `[syncauto] ... not known yet` and left to the player: map them when one turns up. Checked (logs\syncauto2 and its video, the episode 3 replay with the player's Y presses removed): EXCELLENT on all three windows, the tutorial one included.

Hiding the prompt (2026-11-13, `ASURA_SYNCHIDE`, on by default with the automatic QTEs; `ASURA_SYNCHIDE=0` keeps it): the only script event native code sends the track is GetTimeValue (logs\synui1); the ring, the button and the grade are drawn by the track's UnrealScript through its `InHUD` (a BCHUD). On every Synchronic native call with the automatic QTEs on, `InHUD` is cleared; the script sets it again at each window and it is cleared again. The user confirmed the Synchronic sounds no longer play (they went with the HUD).

A Y icon stayed in the middle of the screen after the track (the user's run, logs\rec_20261113_142416_2.mp4 at 0:46; reproduced in the replay). It is the Y prompt icon among the QTE prompt icons (128x128 DXT5 at 014FA000, folded content hash DF3D91A4, dump 18F22E64EC8E0B5A), shown before the hook first sees the track. Calling BCGFxUI_Synchronic.EndSynchronic or BCGFxMovieButton.FinishAll from the host (ue_call_event in uescript.cpp: a script function sent like an event from inside the ProcessEvent hook) did not clear it (logs\endsync2-4). The renderer now leaves that texture out whenever Story Mode hides prompts (`synchronic_hide_enabled`): every other Y prompt is a QTE's, which Story Mode answers without a prompt anyway. Checked (logs\endsync5 and its video): no icon during or after the track, all three windows pressed.

Help popups that pause the game (BCGFxUI_Advertise with `bUsePause`; episode 3's Synchronic tutorial) are closed in Story Mode: once the popup sets `bInputNext` (the "A Close" hint, about a second after it opens), A is pressed once (uescript.cpp; `[story]` log line). An A before that is ignored, and setting `bInputNext` early didn't make it close sooner (logs\endsync2), so the popup still shows for about a second. Found with `ASURA_PROPWATCH=<class>`: logs each property that changed between an object's Ticks (`[pwatch]`).

### Timed, graded QTEs ("Synchronic"): first findings (2026-11-12)

From the user's play: the QTEs with a shrinking ring, graded by timing, are not completed by the QTE skip or the auto-answer. They are matinee tracks, `BCInterpTrackSynchronic`, whose UnrealScript polls five natives (the only ones the class has): IsStartTrack 82950A10, IsEndTrack 82950B50, IsInputOk 82950C80, IsInputStart 82950DA8, IsInputEnd 82950E60 (name/function pairs at 82186F30..). The UI is `BCGFxUI_Synchronic`. Episode 1 has none, so nothing is known yet about where the button and the timing window live.

To capture one: `ASURA_SYNCLOG=1` logs each change of those natives' results (`[sync]`: frame, input clock in ms as `ASURA_INPUTREC` writes it, and the pad state the game was given). At each change of IsInputStart / IsInputOk / IsInputEnd it dumps the track's properties (`[props]`: every UE3 property of the object by name, with its value). A run through a Synchronic QTE with `ASURA_SYNCLOG=1 ASURA_INPUTREC=<file>` should show the window (IsInputOk true), the button field, and when a press was graded. The likely fix then: in Story Mode, press the track's button when IsInputOk turns true (or force the native's result and the grade), the same way for every such track.

`ASURA_PROPDUMP=<exact class name>` dumps the first such object seen in a script event the same way (checked on BCPawn_Player_asr, logs\propdump1).

Testing tip (from the user): Back/Select skips cutscenes, so a run can get past the ones not being tested.

### QTE input codes: the game's own table (2026-11-21)

The judge's input codes are the game's `EBCGameButtonCommand` (the enum behind BCButtonInfo.InputButton; `ASURA_ENUMDUMP=1` prints it at the first QTE, logs\enum2): 0 None, 1 A, 2 X, 3 Y, 4 B, 5 Start, 6 Back, 7 LT, 8 RT, 9 LB, 10 RB, 11 d-pad up, 12 left, 13 down, 14 right, 15 LS click, 16 RS click, 17 LS up, 18 LS down, 19 LS left, 20 LS right, 21-24 RS up/down/left/right, 25 Random_ABXY, 26 Random_LRButton, 27 Random_LRTrigger, 28 Random_LSRS, 29 Random_All, 30 Assult (B), 31 HeavyAssult (Y), 32 Jump (A), 33 Shot (X), 34 FinishAttack, 35 Burst (RT), 36 Stick_Clockwise, 37 Stick_ReverseClockwise, 38/39 LS clockwise / counterclockwise, 40/41 RS clockwise / counterclockwise, 42 RightDown.

The auto-answer (xam.cpp qte_from_judge) had read 17-20 as left/down/right/up. That softlocked the user's AUTOQTE runs: episode 16's "both sticks left" got both sticks pushed right (log rec_20261118_143835: "left stick 2 right stick 2"), episode 18's first QTE (LS left + RS right; the user's own input in replays\rec_20261118_172504 at 111.98 s) got right + up, and probably Lost Episode 2's "stick right" ending. Codes 32 (Jump, an A mash in episode 16) and 35 (Burst) were unknown and answered from the icons (B). All codes but the Random ones and FinishAttack are now mapped; rotations follow 36-41. Checked (logs\autoqte_ep1b, Story Mode forced off with `ASURA_QTESKIP=0`): a left-stick sequence QTE (up, then down; 2 s limit) was answered "left stick 3" then "left stick 1" and passed in 13 frames; the old table would have pushed left first. The episode 18 replay diverges (the user skipped the opening credits), so the other episodes wait for the user's next AUTOQTE run.

Test runs and the user's asura.ini: Story Mode (`invincible`, `qteskip`), 60 fps, vsync and AA in asura.ini apply to test runs unless the environment overrides them (`ASURA_QTESKIP=0`, `ASURA_FPS=30` ...). saves_complete\SAVEDATA.DAT was replaced on 2026-11-21 12:25 with the user's current save (identical to saves\), which opens the Episode Menu elsewhere: the episode 1 recordings (complete_ep1_qteskip.txt and older) now start episode 7's map (BC-S060) instead of BC-S000. No copy of the old completed save exists; episode 1 replays need it back or new recordings.

Prompt icons from episodes 15-22 and the Lost Episodes (mods\dump, 128x128 DXT5): 12 more button icons (X, Y, A in several colours, RB, LS, RS) were missing from tools\prompts_map.txt, so their PlayStation / Switch versions were never made (episode 16's A mash showed the Xbox A). Added and built (assets\prompts).

### QTE judge (2026-11-10)

QTEs are run by an `ABCInputJudgeSystem` actor (seen at 420F1000; vtable 8219BBC8; its native execCheckMissInput is sub_824BA210, which calls vtable+888 = sub_82968BC8 every frame of a QTE). It reads button state from BCPlayerInput's bookkeeping (natives SetPressedButton 829293F8, SetReleaseButton 82929518, SetRepeatButton 82929488, ResetRepeatButton 829295A8, UpdateButtonInputCondition 82929340, UpdateInputList 824B8218; name/function table at 831FF598). The "Synchronic" cinematic-track natives (IsInputOk 82950C80 etc.) are not used by episode 1's QTEs. Active prompts: TArray at judge+0x1C4 {data, count, max} (a second one at +0x1E4 during the rotate prompt), 0x60-byte entries: word 3's top byte is the kind (0 press, 1 mash, 3 simultaneous), word 4 the presses required (15 and 30 for the two B mashes), word 0 is another TArray (one item per input). Decoded from the judge's per-frame method sub_82968BC8: prompt entries are 92 bytes; entry+0/+4 = a byte list of input codes and its count; entry+12 = kind (0 one code at a time, the current one at entry+52; 1 mash; 3 all together; 5 special); entry+28 = how misses are judged. Each code becomes a bit of the pressed-input mask (judge+468 -> +1056) through an UnrealScript function called by name (sub_8291C430). Codes seen in episode 1: 7 LT (bit 6), 8 RT (bit 8), 30 B (bit 3), 17-20 left stick left/down/right/up (bits 16-19), 21-24 right stick (bits 20-23), 37 rotate the left stick (counterclockwise). A, X, Y, LB, RB not seen yet. `ASURA_AUTOQTE=1` now answers from the judge (xam.cpp qte_from_judge) and falls back to the prompt icons only for unknown codes (logged); `ASURA_AUTOQTE=icons` keeps the icon-only answers. Checked (logs\jqte2, replay stopped at 135 s): every episode 1 QTE answered from the judge, prompts gone in 15-26 frames (the user's took 26-48), the single LS prompt now gets "right" (the icon version pushed down). UE3 name indices for the pad keys (from the name table, index = stored word / 2): A A7C, B A7D, X A7E, Y A7F, LB A80, LT A81, LS A82, RB A83, RT A84, RS A85, D-pad A70-A73. `ASURA_QTELOG=1` logs the natives, dumps the judge on prompt changes ([qtejudge]) and its prompt list when it changes ([qtelist]).

### Renderer CPU cost in busy scenes (2026-11-10)

The fleet zoom-out at the start of episode 1 (1,500-1,900 draws a frame) ran at 20 fps: the renderer took 32 ms a frame. `ASURA_DRAWPROF=1` (per-phase time of issue_draw, `[drawprof]` every 300 frames) showed 20 ms in the "shaders" phase, which was really the F9 capture ring checksumming each draw's whole first vertex stream (up to 256 KB per draw, with --log) plus build_shader hashing the full microcode of both shaders for every draw. Now: the checksum samples 256 words; shader code that is reloaded unchanged keeps its generation and issue_draw reuses its lookup (cur_vs/cur_ps); vertex streams already copied into the current ring buffer this frame are reused (same buffer, no memexport since, sampled checksum matches; `ASURA_NOVBCACHE=1` to compare). Result: 15.6 ms for 1,861 draws, a steady 30 fps (6 of 441 frames over 40 ms, was 210). What remains per frame in that scene: textures 4-6 ms (hashing every bound texture once a frame), indices 2-4 ms (CPU index conversion), constants 1.5 ms: the next places to look for 60 fps.

### Scene-cut hitches: unfair critical sections (fixed 2026-11-10)

Camera cuts stalled 0.1 to 0.4 s. Stack sampling (`ASURA_MONSAMPLE=1`) showed the game's render thread waiting on one critical section (entered at 82238564) for the whole frame while a loader thread (loop in sub_82239588, name lookups in sub_8238E050) released and retook it: 48,324 times during one 141 ms wait. Host `std::recursive_mutex` lets the releasing thread barge back in. Guest critical sections are now fair (FIFO hand-off to waiters, no barging; kernel.cpp, `ASURA_UNFAIRCS=1` for the old one). Between frames 200 and 12,000 of the auto-QTE run: 10 frames over 90 ms before, 3 after (the episode load at 1023, the menu at 642, and one 146 ms frame at 10387 with the render thread polling occlusion queries). The game releases one section (40A2D7A4, from 82239430) on another thread than took it; the release is honoured, as before (refusing it hung startup at "checking for downloadable content").

Open: ships sometimes dark and without detail in some runs only (timing, likely streaming); colour banding.

### Memexport: UE3 moves texture memory with the GPU (fixed 2026-11-10)

White distant ships (wrong mip levels), one-frame texture swaps on ships, walls and the Gohma torso (even on a paused, still scene), and the Episode Menu's broken visuals all had one cause. The game runs a vertex shader (vs 32F7068C769B5B04, point lists of 64 to 16384 points) whose exports go to eA/eM (export registers 32 to 37) instead of a position: Xenos memexport. UE3's texture pool uses it to move and copy texture memory (8 KB to 1 MB per draw, 16 bytes per point, format 32_32_32_32_FLOAT). The renderer ignored those exports, so moved textures kept stale or other textures' data at their new place, worst in the small mips.

Now: the translator marks such shaders (`XShader::memexport`), keeps eA/eM in locals, and flushes them at each `alloc` and at the end (`mx_flush` in kMemExport, decoding eA as Xenia does: x = 0x40000000 | base in dwords, y = 2^23 + index, z = format word, w = 2^23 + count). Moves keep raw bits (`max(a,a)` becomes a copy in these shaders, or denormal patterns would flush to zero). The vertex shader writes (address, value, mask) records to a UAV (needs feature level 11_1); issue_draw draws the vertices as points with no target, reads the records back (a GPU sync per memexport draw) and writes them into guest memory; textures used earlier in the frame re-check their data (`g_mxEpoch`). `[mx]` lines log the first 20 draws (`ASURA_MXLOG=1` all of them); `ASURA_NOMEMEXPORT` turns it off for comparison. Shaders without memexport compile from the same source as before.

### Broken small textures (earlier notes)

Explosion sprites drawn as squares with scrambled content; likely the same on the pause screen. Those sprites use 2:1 DXT1/DXT5 textures (mostly 64x32, also 256x128 and 256x32) whose fetch pitch is 128 for a 64-wide texture. Their memory holds data laid out for twice the height (`ASURA_TEXDBGWIDE=1` logs an occupancy map per texture, one character per 256 bytes), with zero gaps where the image comes out black. Our tiled layout matches Xenia's (texture_util.cc), so: either the fetch describes a smaller mip of a larger streamed texture, or the data in memory is incomplete. `ASURA_NOMIPS` does not change them.

### Testing aids added 2026-11-10

- `ASURA_INPUTREC=<file>` records the pad (one line per change, ms since the first poll); `ASURA_INPUTPLAY=<file>` plays it back instead of the pad. Cutscenes line up within a few frames; logs\pilot7\input.txt is a recorded run through the first part of episode 1.
- Scripted input steps: `W` both triggers, `K` both sticks down, `C` left stick circling counterclockwise.
- The shader manifest (cache\shader_manifest.txt, out of git) records whole microcode for Asura ("V"/"P" lines) on every run (`ASURA_NORECORD` turns it off), and the next start compiles those shaders first. Keep it across all play sessions: the game is long, so it has to be collected while playing.
### Shader precompile (2026-11-10)

As in BCR2, the shipped manifest holds no game code. `shader_manifest.txt` (repo root, in git) lists `vs|ps <key> <paramGen> [index=value ...]`: the key is a hash of a shader container's microcode in the player's own game files, plus the words the game patched when it bound the shader (only vertex shaders: about 21 words each, their vertex fetches). On start the host loads the shader index, `cache\shader_index.bin` + `shader_code.bin` (out of git), building it first if it's missing (about 1.5 minutes, progress shown; `asura.exe --build-shader-index` does it by hand and reports coverage). Then it compiles every manifest shader. Every run records new shaders (`ASURA_NORECORD` turns it off): a reference line when the index holds the shader, and always a whole-microcode line in `cache\shader_manifest.txt`, which backs up shaders the game files don't hold and is converted to reference lines at the next start.

Where the shaders are (shaderindex.cpp):
- Cooked packages are UE3 compressed chunks (tag 9E2A83C1, block size, sizes, a size pair per block, the blocks), each block XMemCompress LZX with a 128 KB window in 32 KB frames (2-byte compressed size per frame, or FF + 2-byte output size + 2-byte compressed size). 14 packages are compressed whole (with a `.uncompressed_size` file); the rest have a plain summary and compressed body chunks. Decoded with libmspack's lzxd (LGPL 2.1, `thirdparty\libmspack`, in git).
- Global shaders: plain containers (magic 102A1100 pixel, 102A1101 vertex) in `GlobalShaderCache-Xbox360.bin`.
- Material shaders: inside each package's ShaderCache export, in compressed chunks `[uncompressed size][compressed size]` (big-endian) followed by an XMem LZX stream, each holding a run of containers. Found by tracing: the game's heap holds the unpacked chunk (`ASURA_SHADERFIND=<n>` logs where a new shader's microcode sits in guest memory), and LZX streams in the export with container magic in their output gave the layout.
- Coverage of the 465 shaders recorded so far: all 268 pixel shaders exactly, 187 of 197 vertex shaders by the closest container (same length, fewest different words); the other 10 (24 to 138 words) aren't in the packages (likely the D3D runtime's own shaders in the executable) and stay in the local record. 19,500 shaders in the index.
- Debug modes of asura.exe: `--unpack <package> <out>`, `--pkg-info <package> [class]` (UE3 v841 summary and exports), `--find-shaders <file>`, `--probe-lzx <package> <start> <length>` (hex).
- The F10/DUMPFRAME surface dumper decodes half float, 10-bit, 16-bit and two-channel formats. `ASURA_TEXDUMP` no longer runs out on movie frames.
- Fixed: the 10-second thread monitor read a stale guest stack pointer and the access violation ended the process a few frames later (two replays died silently); every read is checked now. Resolving one buffer in two formats each frame reuses the previous surfaces instead of creating textures twice a frame.

### Input (2026-11-09)

The pad works (XInput slot 0 is user 0). The main menu had stopped responding because the game opens a system message box ("saved data does not exist") and then ignores input until it hears the system UI close: every XamShow*UI now sends XN_SYS_UI 1 then 0 to the listeners. After that: the save is created (`saves\SAVEDATA.DAT`), all five DLC packs mount (DLC0-DLC4) and the Episode Menu works. Seen: a checkered garbage band along the top of the Episode Menu (a rendering bug, not yet looked at).

### Testing aids and saves (2026-11-09)

- `ASURA_SKIPINTRO`: the autosave notice and the four logo movies are served as one-frame copies made from the originals (`cache\intro\`, built by the host on first use; `tools\bink1frame.py` does the same by hand). A missing or empty movie is a fatal "I/O failure" in this game, so they must stay valid Bink files.
- The user's completed save: `C:\dev\asura\SAVEDATA.DAT` is a console `CON` package; its one file (`SAVEDATA.DAT`, 50,193 bytes) is installed as `saves\SAVEDATA.DAT\SAVEDATA.DAT` and the game accepts it (the Episode Menu opens on Part IV, Episode 19). The game's own fresh save is kept in `saves_backup\`.

### Episode Menu ring (open)

The user reports the portrait ring "revolving around a fixed point instead of rotating around the portrait"; captures show the ring and the portrait apart, with a white disc where the portrait should be. Ruled out so far (frame dumps at the Episode Menu, `ASURA_DRAWPRINTFULL=4213EBD96F9DECE3`): the Scaleform vertex shader translation (its odd swizzles compose to a plain 2D transform), the vertex position decoding (16_16, high half is x), and the matrices themselves (axis-aligned scales with 16:9 aspect; the rotated element is a proper rotation about its own origin). So the placement comes from the game's CPU-side UI logic. Also ruled out: vertex shader ABC6D461 (a real constant-output shader, its draws are empty on hardware too), `mfocrf` (XenonRecomp hard-codes cr6, but this game only uses cr6), the unaligned vector loads (`lvlx`/`lvrx`, standard Unleashed versions), the offscreen passes (the 328x184 resolves come out black but don't move anything).

Reference (user's Xenia shots): the ring, the petal frame and the portrait share one centre at about (1100, 360), and five episode rows with thumbnails show. A later Xenia shot (completed save, Part I): ring centre at about (1080, 375), the gold petal frame around it, the portrait inside lit by a yellowish glow that slowly fades in and out; five rows (Episode 1 highlighted in olive, the rest greyed with faint thumbnails behind the text), EASY/NORMAL/HARD columns with gold marks, a scroll bar right of the rows, no checkered band at the top. Here, on the episode detail screen (frame dump, `logs\run38.log`): ring pieces at (1079.5, 371.5) except one piece exactly (-128, -128) px off, the two big petal-frame shapes (2298 and 1146 vertices) at (1172, 72) and (1173, 4), the portrait and a white backing disc elsewhere. A clean 128 px offset on some clips points at wrong data in some display-list matrices (CPU side), not at the renderer. Next: find the Scaleform code that composes a clip's world matrix and watch the -128 clip's matrix being written (hardware watchpoint on its guest address), then check the instructions on that path, starting with the vector ones this project or BCR2 added to XenonRecomp (vpkd3d float16_2, vctuxs, vpkuwus/vpkuhus, ...). Also seen: a checkered band along the top of the Episode Menu, and only the selected episode row drawn.

### Sound (2026-11-09)

Working, confirmed by ear by the user: title music (speed, pitch) and menu sound effects. `audio_out.cpp` is BCR2's WASAPI output (48 kHz stereo, 5.1 folded down, the device's buffer paces the game's audio callback). `xma.cpp` emulates the XMA decoder with FFmpeg's XMA2 decoder (`thirdparty\ffmpeg`: BtbN ffmpeg-n8.1-latest-win64-lgpl-shared-8.1, 80,304,622 bytes, SHA-256 7f2cd74c2805437d7f07739fdd7bea7c9d851ee2dba9503fc8e7d60c24a57447; out of git, DLLs copied next to the exe by the build).

Things that mattered:
- XMA registers are little-endian (the game uses lwbrx/stwbrx). 0x600 is the context array's physical address, read once at start-up, so it's set before the game boots. Kick 0x650-0x659, lock 0x690-0x699, clear 0x6A0-0x6A9, one bit per context; XAudio2 locks and kicks each stream every audio frame.
- Register writes are events, so the register page (0x7FEA1000) is read-only and writes are trapped (fault, single step, apply). Lock order: the trap critical section, then the context lock. The worker must never write the page itself while it is protected (it did, and aborted the process).
- Context fields follow Xenia's XMA_CONTEXT_DATA; context updates are compare-and-swap on the big-endian words.
- Not done: Bink movie audio (none heard yet), gameplay voice and music not yet checked, `ASURA_NOXMA` turns the decoder off.

### Wanted later (from the user, 2026-11-09)

- 60 fps play, and a 24 fps mode for FreeSync/G-Sync displays (both done: see "60 fps mode" and "24 fps mode").
- Watch mode: quick-time events and button prompts complete themselves, and the on-screen display is hidden, to watch the game as a film.

### Next

1. Input past the title screen (XInput works; keyboard and mouse are BCR2's kbm.cpp, not ported), then play into the first episode and look for rendering bugs.
2. Audio: WASAPI output from BCR2, then XMA decoding (UE3 plays its sound as XMA; BCR2 never needed it).
3. Saves and the `cache:` utility drive, then the menus with real input.

## Setup (asura_setup.exe, 2026-11-23)

`host\setup.cpp` builds `host\build\asura_setup.exe` (its own small target: `host\build.cmd --target asura_setup`). It finds the player's files, checks each by exact size and then SHA-256, and asks for what is missing. The ISO and the title update are required. Part IV is presented as strongly recommended (episodes 19-22). Episode 11.5, Episode 15.5 and Lost Episodes 1 and 2 are optional. It looks in the data folder, `gamefiles\`, the exe's folder, `Documents\Xenia`, Downloads, Desktop and Documents. If something is still missing, it offers a folder search or an all-drives search, then a file picker for each missing file. It notes near misses (an `Asura*.iso` or a 43430817 content package of another size or hash) as "different version". Results and a hash cache go to `game\sources.ini` (ignored by git). `--check [--search <dir>] [--drives] [--report <file>]` runs without dialogs. `--hash <file>` prints a file's hash. Unpacking (xdvdfs, STFS, delta patch, image) is not part of it yet.

Known-good files (the user's copies):

| File | Size | SHA-256 |
|---|---|---|
| Asura's Wrath (World).iso | 8,738,846,720 | b94db72ab0dcef88e14f47e820ef42502b3ebca246d50d564776e630287fd423 |
| TU_11K620N_000000K000000.0000000000085 | 626,688 | 43914d513122c49afa70f051143f4b3b89279e5d9ef05f2ec73abc604c4dc0a0 |
| 78E95E38... Part IV | 1,769,050,112 | 543e5273cf788cd9c5e47dcc3d629eb8a88f6996f6f46c2269bba800742be787 |
| 8A6811EC... Episode 11.5 | 1,163,853,824 | 17c6b0f27d9c6d67c6693dd3712f3fb2d9bc2837d226c418302b3141b8c22ae2 |
| E2AFB00E... Episode 15.5 | 1,322,115,072 | 69c8d489c295086b755ac635a4c9279e394cb893a817e31cffd7580d00efff16 |
| 981ED336... Lost Episode 1 | 164,962,304 | 3a1315c5cbf102da29b9a55ff591be36cfebb2c64b5eade9b116b59eed24e089 |
| F56F8734... Lost Episode 2 | 251,736,064 | 9fa7e282990404043b94d8f07ae53c8a6457474dd8a8becceb5e69f9d07d5a37 |
| derived: private\default.xex (from the ISO) | 19,644,416 | c7e324a807a4407239b8fbfabe4377c0623889daa772eadac42c8b8f86782479 |
| derived: private\default.xexp (from the TU) | 573,440 | 918cdee90389f27dee0bfe1bdfd758bc52cc4148666dcae1e35a1c0297f2005c |
| derived: private\default_patched.xex | 20,529,152 | 5c00e0580849cc46119e7003a7caede861b663c70f767f5188e84fd4b31ffbaa |
| derived: private\image.bin (xexinfo.py of the patched xex) | 20,512,768 | 0d97444aff937e52164c45dc23cb561fae9ee60e958f61f47a92d4c0df0b1759 |

### What the title update changes

Base executable built "Dec 7 2011 23:41:44", TU "Jan 31 2012 13:59:49" (Scaleform build strings). The XEX version goes from 5 to 0x105, and the TU package holds only `default.xexp`, with no data files (`UPDATE:` stays empty). Comparison of the two unpacked images: both have 37,915 `.pdata` functions. With branch displacements and address immediates masked, 37,914 are identical. The one real change is sub_828EE6A0 (444 -> 460 bytes): after `XMarketplaceCreateOfferEnumerator`-style code (sub_829B6788, which calls XNetLogonGetTitleID and XamUserGetXUID), XamEnumerate, and copying the 104-byte offer records, the TU adds `lwz r3,0x58(r1); cmplwi r3,0; beq +8; bl 0x82BBC5F0`, i.e. it closes the enumeration handle that leaked. This is a Live marketplace (DLC offer list) handle leak and nothing else. Every function after it moved 16 bytes (and the linker reordered others), and only 6,679 functions kept their address.

So the game works the same without the TU. This build still needs it, because ppc\, config\asura.toml, switch_tables.toml, the hooks and the patch scripts all use the TU's addresses (entry 82B75160 against 82B75150 on the disc). Dropping the requirement would mean recompiling from the disc xex and remapping every hard-coded address.

Decision (user, 2026-11-23): the TU stays required; the build is not retargeted to the disc executable.

Superseded (user, 2026-12-20): setup needs only the disc image. The build still runs the updated program; setup makes it from the disc's `default.xex`. `host/tudelta.lzms` (compiled into asura_setup, made by `tools\tudelta_make.cmd`) is a list of runs of words, each with its place in the disc's program, plus the new function's few words. `host/tudelta.h` copies the runs and carries branch displacements and pointers through the same map. The result must match the updated program's SHA-256 (`default_patched.xex` in the table above), or setup stops. Checked: `asura_setup --unpack` in an empty root with only the ISO, 11 s, both private\ files identical to those made from the TU.

### First-start shader screen and faster generic vertex shaders (2026-11-23)

- The "Compiling shaders... NN%" screen is now drawn with GDI text and a progress bar (xenos.cpp `progress_picture`, via `draw_overlay`). It used BCR2's pictures of the game's text (`assets\keys\shader_msg` and so on), which don't exist here, so it had been a black screen. One percentage covers every phase: building the shader index (0-15%, first start only), then compiling the manifest shaders. The window title shows it too.
- Order on start: the manifest shaders (the ones the game is known to use, about 4,500) compile in the foreground behind that screen. During that phase, 17 extra threads (cores - 7) join the 6 background compile workers and stop when the queue is empty. The full warm-up of every indexed shader (19,500) starts afterwards in the background, as before. `ASURA_PSWARMFG=1` runs the whole warm-up in the foreground first (about 7.5 minutes cold before the fix below).
- Cold start (empty cache, `ASURA_SHADERCACHE=<empty dir>`) to the game: 69-73 s on this machine (24 cores: 8 P + 16 E). It was about 8 minutes with the whole warm-up in the foreground, and the vertex shaders took most of that.
- Why generic vertex shaders were slow: each vertex fetch wrote `r[dr]`, a register picked at draw time, which made the whole register file an indexed array. fxc then took about 3.7 s for a typical one (up to 34 s), against 1.1 s with fixed registers, and its output was twice as large (222 KB against 103 KB of bytecode). The game really does move fetches between registers per mesh (r2 -> r4, r0 -> r3 ...: the vertex layout). So a fetch now writes through selects over the registers the shader's own fetches write (`@VFR@`/`@VFW@` markers filled in by translate_shader, `XShader::fetchDstMask`), and `vs_extract` sends a variant whose fetch writes any other register to its own compile. Coverage is unchanged: 1,174 generic, 26 on their own (all "not in the shader index"), the same as before. Median generic compile 1.5 s instead of about 3 s on the same threads.
- Checked: the episode 1 short replay at frames 1,200-9,000 every 300, generic against `ASURA_STATICVS=1`. Frames match until the static run's in-play compiles make the wall-clock replay drift (from about 5,400), and both look correct throughout. No compile failures.
- Compile throughput is limited by the hardware, not by a lock: 23 separate fxc processes are no faster than 23 threads.
- `ASURA_PSWARMTIMES=1` logs each warm-up compile (`[pswtime] kind ms words bytes hash`) and writes the HLSL of any compile over 8 s to the cache folder as `slow_<hash>.hlsl`.
- The user's shader cache is stale after this change (every generic vertex shader's source changed), so the next start shows the screen once.

### Setup: adding DLC later (2026-11-23)

After the first setup (disc and update verified in `game\sources.ini`, both files still there), running `asura_setup.exe` again opens a DLC screen. It lists each DLC as installed, verified but not unpacked, or not added. Yes picks package files (several at once; names don't matter, since each is identified by size and SHA-256), No searches a folder, Cancel closes. `--add-dlc` goes straight there, `--full` reruns the whole setup, and `--add <file>...` does the same without dialogs. The first setup also unpacks every verified DLC at the end now. Unpacking: setup.cpp `install_dlc` (BCR2's STFS reader, wide paths) writes `game\dlc\<content id>.tmp`, moves it into place, and writes `<content id>.name` with the package's display name, as xam.cpp's `list_content` expects. Checked with `--add` into a scratch root: Lost Episode 1 (108 files), Lost Episode 2 (126) and Part IV (614 files, 9 s including the hash) are byte-identical to the existing `game\dlc` copies with the same `.name` text; the TU is recognised as "not a DLC" and NOTES.md as "not an Xbox 360 content package". The dialog version of the DLC screen has not been clicked through.

### Setup: unpacking the disc and the title update (2026-11-23)

Setup now makes everything the host loads from the player's verified files (setup.cpp `unpack_game`): `game\disc\` (all 2,291 disc files except `$SystemUpdate\` and `default.xex`, read with an XDVDFS reader ported from tools\xdvdfs.py), `game\update\`, `private\default.xex`, `private\default.xexp` (from the TU package), `private\default_patched.xex` (XenonRecomp's `XexPatcher::apply`, vendored in `thirdparty\xexpatch` with tiny-AES-c and TinySHA1; LZX from thirdparty\libmspack) and `private\image.bin` (tools\xexinfo.py's flat image, ported). Each private file is checked against the hash table in the Setup section; a step whose output is already there and correct is skipped, and the disc counts as unpacked when every file is present at its size. The interactive setup offers it once the disc and update are verified (also from the DLC screen, if it isn't done); `asura_setup.exe --unpack` does it without dialogs, DLC included.

Checked: `--unpack` into an empty scratch root (with a copy of game\sources.ini) took 17 s for the game and all five DLC; the four private files matched the known hashes, and all 3,183 files under `game\` were identical (size and MD5) to the existing `C:\dev\asura\game`. asura.exe with `ASURA_ROOT` set to that root built the shader index and reached the title screen. Not covered: the root's `shader_manifest.txt` (the shader record, kept in the repo root) wasn't there, so nothing was precompiled. A release layout must ship that file beside the exe or the data root.

### Setup window (2026-11-23)

The chain of message boxes is replaced by one window (setup.cpp `run_window`): a row per file (ISO, TU, the five DLC) with a path box, Browse... and a status (green "Verified", "Verified, installed" or "Installed"; red "Not found", "Not added" or "Wrong file"; grey "Searching..." or "Checking... NN%"). Files can be dropped on the window: one file dropped on a row goes to that row, otherwise each goes to the row its size matches. A path typed or pasted into a box is checked when the box loses focus (or on Enter). OK is greyed out until the ISO and TU rows are green; "Installed" counts, so a later run to add DLC doesn't need the disc image again. OK unpacks the game if it isn't in place and every verified DLC that isn't installed, then shows what was done and closes. "Search a folder..." scans a folder for the files still missing. On opening, the window looks in the usual places and the paths saved in game\sources.ini (instant through the hash cache). A mismatching file found there (another `Asura*.iso`, for example) shows as "Wrong file", unless that part is already installed.

Work runs on one worker thread on a copy of the State (search, per-row checks, unpack). Progress reaches the window through `g_progressHook` (the old IProgressDialog is used only when no hook is set), results come back as WM_APP messages, and the window thread merges them into the real State and saves sources.ini. "Stop" (the Close button while something runs) cancels the current job. Per-monitor DPI aware, common controls v6 (manifest dependency in the source), the system message font. The no-dialog modes are unchanged: `--check`, `--unpack`, `--add <file>`, `--hash`; `--full` and `--add-dlc` are gone, since the window covers both.

Checked with screen captures in scratch roots: an empty root (all red, OK greyed), the user's root (all "Verified, installed"), a root with only the private\ files and game\disc\BCGame (ISO and TU "Installed", DLC red, OK enabled), and a decoy `Asura test.iso` ("Wrong file" with the path, OK greyed). OK on a root holding a copy of sources.ini unpacked the game and all five DLC in 22 s with the progress bar moving, then reported each step. Not checked by hand: real drag and drop, and the folder search from the button (the same search code as `--check --search`).

### Release folder (2026-11-23)

`tools\make_release.ps1` builds both programs and gathers `release\AsurasWrathRecomp\` (out of git; 146 MB): asura.exe, asura_setup.exe, the three FFmpeg DLLs, the Visual C++ runtime (msvcp140, vcruntime140, vcruntime140_1, copied app-locally from the installed Visual Studio's VC\Redist), shader_manifest.txt, README.txt and licenses\ (FFmpeg, libmspack, XenonRecomp, tiny-AES-c). Nothing from the game is included; setup unpacks the player's files into that folder. `-NoBuild` skips the build, and `-Out <folder>` writes elsewhere. Not included: assets\prompts, which are made from the game's icons (Button Labels falls back to the Xbox prompts without them).

Changes for it: asura.exe's data root falls back to its own folder instead of C:\dev\asura (kfile.cpp). With no private\image.bin it offers to open asura_setup.exe beside it, or explains, instead of exiting silently (main.cpp). Setup's completion message asks "Start the game now?" when it finds asura.exe beside itself or in the data folder.

Checked on a copy of the release folder in scratch: asura.exe with no data showed the setup offer and exited. `asura_setup.exe --unpack` (with a copy of game\sources.ini) unpacked the game and the DLC in 21 s. asura.exe then built the shader index, compiled 2,698 shaders in 59 s behind the progress screen (3,634 manifest references found, read from the release folder's shader_manifest.txt), and reached the title screen. About 200 s from launch to the title on a fresh install.

### Select+Start switching away (Alt+Tab from Steam's controller layouts) (2026-11-23)

The user lost focus when holding Select+Start. Windows' own controller shortcut for the app switcher is a long press of the Xbox button, not this. Steam was running, and Steam's controller layouts send keyboard and mouse input to any program that isn't a Steam game. `controller_base\chord_xboxone.vdf` binds Start, held with the chord button, to `key_press LEFT_ALT` + `key_press TAB` as a toggle (Alt stays held, so the switcher stays open). `desktop_xboxone.vdf` binds Start to Escape, Back to Tab, and the right stick and triggers to the mouse. host\inputguard.h installs low-level keyboard and mouse hooks that drop injected input (LLKHF_INJECTED / LLMHF_INJECTED) while one of the process's windows is in front: Alt, Tab, Escape and the Windows keys in both programs, and all injected mouse input in asura.exe (the game reads only the pad; setup keeps it so a controller can still drive the cursor there). The real keyboard's Alt+Tab is untouched. Installed on asura.exe's window thread (xenos.cpp window_thread) and setup's window loop. `ASURA_ALLOWINJECTED=1` turns it off.

Checked in setup: a SendInput Alt+Tab while setup was in front switched away with the guard off, and setup stayed in front with it on. Not checked: the user's actual Select+Start chord (whichever Steam layout maps it), and the game window (the same hook, on its window thread). If the chord comes from something that doesn't send keystrokes (Game Bar, the Xbox app), this won't catch it.

### Ready for a tester's PC (2026-11-23)

- Problems the player sees instead of a silent exit or hang (`report_problem` in main.cpp): it writes `logs\<kind>_<date>.txt`, shows a message naming the file, and ends the process. Used by:
  - an unhandled crash (SetUnhandledExceptionFilter; the same details the vectored handler prints, plus a MiniDumpNormal `.dmp`, about 70 KB);
  - an indirect call with no recompiled function;
  - the UE3 fatal-error hook (it used to park the thread forever; `ASURA_FATALHANG=1` keeps that for debugging; no `[fatal]` line in any of the 217 logs, so normal play doesn't reach it);
  - no Direct3D 11 device (`ASURA_NOGPUOK=1` keeps running without rendering).
  `ASURA_TESTCRASH=1` crashes on purpose. Checked: a report and a 68 KB minidump were written, the message named the file, and OK ended the process (exit code 3).
- Release: the README has requirements (Windows 10/11 64-bit, Direct3D 11 GPU, an XInput controller since keyboard isn't supported, about 11 GB, not Program Files, the SmartScreen "Run anyway" step) and how to report problems. `asura_debug.cmd` starts the game with `--log` and `ASURA_SHOTRING=0` (no F9 frame ring, which costs gigabytes). `release\AsurasWrathRecomp.zip` (53 MB) is the file to hand out.
- Known limits for a foreign PC: the exes are unsigned, and the low-level keyboard hook (inputguard.h) may make some antivirus programs suspicious. The host opens files with ANSI paths, so a folder path with characters outside the system code page may fail. CPU needs SSE4.1. assets\prompts (PlayStation / Switch prompts) are not included.

### Changing the internal resolution no longer recompiles shaders (2026-11-23)

Every pixel shader had the render scale written into its source as a number, in the guest-pixel snapping (`floor(In.pos.xy/2.0)`, translate_shader). The compiled-shader cache is keyed by the source, so each new Internal Resolution meant a full recompile behind the "Compiling shaders" screen, and both stamps (precompile.stamp, pswarm.stamp) included the scale too. The scale is now a shader constant (`vpRs` = scale, 1/scale, in the CS cbuffer after vpSnap; StateCb has a static_assert that it fits the 4 KB buffer), and the stamps no longer include it. This change itself recompiles everything once. Checked: a cold cache filled at 2x, then a run at 3x with the same cache said "already compiled ahead of time" and compiled nothing during play; the episode 1 short replay at 3x (frames 1500-2100) shows natural colours (the colour-table snapping still works; it was the scale-3 green bug). The colour-to-depth helper shader (`#define RS`, one shader, compiled at start) still takes the scale in its source.

### Beta test package (2026-11-23)

`tools\make_release.ps1 [-Version 0.1.0-beta.1]` now makes `release\AsurasWrathRecomp-<version>\`, a zip of the same inside a folder of that name, and `<zip>.sha256.txt`. It refuses to build with uncommitted changes to tracked files, so a package always matches a commit (`-AllowDirty` overrides and marks the commit "-dirty"). It stamps the version and commit into both exes through `host\generated\build_version.h`, read by `host\version.h` and deleted after the build. version.h is touched before and after, because Ninja doesn't notice a newly created header that is included only if present. The script checks the stamp is in asura.exe. The version shows in both window titles, the first log line (`[version] ...`) and every problem report; ordinary builds say "dev". The package adds BETA_TESTING.txt (what to try, what to report, a report template, known issues) next to README.txt and asura_debug.cmd.

Path length: the longest file under the data folder is 114 characters (`game\dlc\981ED336...\DLCCOLLABO01\CookedXbox360\BC-S260_STE_A0030-0030_LOC_JPN.xxx`, 4 more while unpacking), and the host opens files with ANSI paths limited to 259. So the data folder's own path may be at most 140 characters (`ASURA_MAX_ROOT_LEN`, version.h). Setup says so and keeps OK greyed out, `--unpack` refuses, and asura.exe warns at start. Found when a test unpack in a deep scratch folder failed on one Lost Episode 2 file.

Checked from the zip: the checksum matched; a 181-character folder was refused; a 139-character folder unpacked the game and five DLC in 22 s; asura.exe showed "Asura's Wrath (recomp) 0.1.0-beta.1" and logged the version, compiled shaders in 61 s and reached the title screen.

### Shader screen stuck at 90% under Proton (beta report, 2026-11-28)
Report: Ayn Odin 3 (Snapdragon 8 Elite, Turnip, GE-Proton 11-14 arm64). The first-start shader screen stopped at 90% on every attempt, also after clearing the cache, and the game would not start with `--log`.
Likely cause, not yet confirmed from a log: the release ships no d3dcompiler_47.dll, so under Wine/Proton `D3DCompile` is Wine's built-in compiler (vkd3d-shader), not Microsoft's. The precompile screen waited for every queued compile with no time limit, so one compile that never returns held it forever.
Changes:
- The first `[shader]` line now names the HLSL compiler DLL, its version, the Wine version when running under Wine, and the core count.
- While the screen waits, any compile running for 15 s or more is logged every 15 s, and its HLSL is written to `shadercache\stuck_<hash>.hlsl`.
- After 45 s with no compile finishing (`ASURA_PRECOMPILESTALL=<s>`, 0 = wait forever), the screen closes and the game starts. The rest keep compiling in the background, and the precompile stamp is not written.
- A compile that took more than 20 s is logged when it ends.
- Test: `ASURA_TESTHANGCOMPILE=1` makes the first queued compile never return. Checked on a cold cache: the screen let go 45 s after the last compile finished, and the game rendered. The stuck shader was logged and its HLSL saved.
A draw that must wait for a stuck shader (full-screen passes, large batches) could still stall in game.

The fix under Proton: Microsoft's compiler ships with the game. The exe no longer links d3dcompiler.lib. `load_compiler` loads it at first use, in this order:
1. `ASURA_D3DCOMPILER=<path>`
2. `asura_d3dcompiler_47.dll` beside the exe
3. the system's `d3dcompiler_47.dll`

It then calls `D3DCompile` and `D3DCreateBlob` through pointers. If none of the three loads, a message box says so.
The build copies the Windows SDK's redistributable `Redist\D3D\x64\d3dcompiler_47.dll` (10.0.26100.9457, Microsoft-signed; it imports only kernel32, advapi32 and rpcrt4) into `host\build` under that new name. make_release.ps1 ships it and refuses to package without it. The new name matters: under Wine a file named d3dcompiler_47.dll would load Wine's built-in compiler instead.
Checked on Windows:
- On a cold cache it loaded and compiled 2,508 shaders in 30 s.
- With the warm cache it reached the game.
- With the file removed it fell back to System32's copy and reached the game.

The few `internal error: argument pulled into unrelated predicate` refusals were there with System32's compiler too (logs from 2026-11-16 and 11-22): an fxc bug on those shaders, not caused by this change.
The README and BETA_TESTING texts now tell Proton/Wine players to log with `ASURA_LOG=1` (Steam launch options `ASURA_LOG=1 %command%`). Still unconfirmed on the tester's device.

### Language setting and launcher (2026-11-29)
**Languages on the World disc.** `BCGame\CookedXbox360` holds:
- English (INT) and Japanese (JPN) in full: 505 per-level `_LOC_` packages each (voices and text).
- French, German, Italian and Spanish (FRA, DEU, ITA, ESN) as text only: `BCGame_LOC`, `Startup_LOC` and `Coalesced_<suffix>.bin`. They play over the English voices.
- Movies have per-language copies too (`00_AutoSave_Xenon_FRA.bik`, ...).

**How the game picks.** It asks `XGetLanguage` and `ExGetXConfigSetting(3, 9)`. Both used to answer 1 (English); now both answer `settings_xlanguage()` (options.cpp). The choice comes from:
- `ASURA_LANGUAGE=<name>` set by hand, or
- asura.ini `language = auto|english|japanese|french|german|italian|spanish`.

It is resolved against the player's files: a language whose `Coalesced_<suffix>.bin` is missing falls back to English. `auto` follows the Windows display language when the game has it. Read once, so a change applies at the next start. The log line is `[options] language ...`.

**Checked:**
- French: the title reads "APPUYEZ SUR START", and the game opened `Coalesced_FRA.bin`, `BCGame_LOC_FRA.xxx`, `Startup_LOC_FRA.xxx` and `00_AutoSave_Xenon_FRA.bik`.
- Japanese: the game opened the JPN versions of the same files, but the title still reads "PRESS START" (presumably as on the Japanese console).
- Not yet checked in a played scene: Japanese voices and subtitles.

**asura.ini schema.** It now lives in `host/settings_ini.h`, header-only. Both the overlay and the launcher use it, so they read and write the same keys. The file header now says it is written by both.

**asura_launcher.exe** (`host/launcher.cpp`) is a small Win32 window, built and shipped next to asura_setup.exe. It shows:
- Every overlay setting: internal and output resolution, frame rate, vsync, gamma, anti-aliasing, texture filtering, button labels, Show FPS, Skip splash screens, Invincibility and Automatic QTEs.
- Language, listing only the languages present, with a note on voices and text.
- "Record a log", which adds `--log`.

Each change is saved to asura.ini at once. Buttons:
- Play saves the settings, starts asura.exe, and closes the launcher.
- Set up / Add DLC runs asura_setup.exe and looks at the files again when it closes.
- Open folder opens the data folder.

Play is disabled until `private\image.bin` and `private\default_patched.xex` exist (asura.exe's own check). asura.exe still starts on its own, with the settings last saved.

Checked: it opens on the user's ini without writing it. Choosing French, PlayStation labels and Automatic QTEs off changed exactly those keys. Play with "Record a log" started `asura.exe --log` with the shipped compiler and the language logged.
The overlay has no Language row yet: the language is chosen in the launcher or in asura.ini.

### Late frames logged automatically; captures no longer stall (2026-11-30)
**What the user's beta 2 run showed.** Episode 1 at 60 fps with `asura_debug.cmd` and F9 presses, log `logs\asura_2026-11-30_10-44-55.log`.
- The sustained drops were the F9 captures themselves. Each burst saved every third frame for 180 frames, and each save read the copy back at once (waiting for the GPU) and wrote an 8 MB BMP in the frame.
  - Before each press: 0-8 slow frames in 5 s. After: about 60, with 8-16 ms per frame of "prep".
- The real hitches:
  - Texture batches: 30-66 ms frames converting 10-25 MB of new textures (frames 13318, 25504, 15994, 22205, 10853).
  - The 1-second stall at the cut to Mithra (frame 17189: draw 1027 ms, 77 uploads, 42 MB). It's intermittent and was not hit in the test run below.
  - A 664 ms frame the renderer barely touched (5866).
  - Present waits of 15-41 ms around frames 3000-3300.
- That run used `C:\dev\asura` as its data root: the data root is found up to three folders above the exe, so a package under `release\` uses the development folder's game files, settings and logs.

**[hitch] lines.** With `--log`, every frame later than 1.5 frames of the target rate (25 ms at 60 fps, 50 ms at 30; `ASURA_HITCHMS=<ms>` to change) gets a `[hitch]` line. It holds:
- The draw phases. The draw profiler (`kDrawProf`) is now on with `--log`.
- Texture conversion time, uploads, compiles, left-out draws, resolves, present, prep and waits.
- `other`: what none of those account for, meaning the game's own threads.
- The game's file reads that frame (count, KB, ms) and the last level package read. These come from counters in `kfile.cpp` `read_at`, through `io_frame_stats`.
- `capture=1` when a capture is running.

Hitches of 150 ms or more (`ASURA_HITCHSHOTMS`) also save the next frame as `_debug_capture\hitches\hitch_<frame>.bmp`, 40 at most.

**Captures without stalls.**
- F9 bursts, `ASURA_SHOTDIR` shots and hitch pictures copy the back buffer into a pooled staging texture (`queue_shot`). `pump_shots` maps it 1-3 frames later (`DO_NOT_WAIT` until 3 frames old). A writer thread converts it and writes the BMP.
- The F9 ring's dump still has to map at once, because the ring reuses its slots, but its files are written on the writer thread now.
- `ASURA_SHOTBURSTAT=<frame>` starts the no-ring F9 burst at that frame, for testing.

**Checked.** Episode 1 replay at 30 fps, `logs\hitchlog1.log`, burst at frame 5000:
- During the burst, prep averaged 0.38 ms and no frame went over 40 ms. All 60 pictures were saved.
- Six `[hitch]` lines. The startup hitch (frame 927, 1017 ms) is 798 ms "other" plus 138 ms in draw calls. A new one at frame 5315 (677 ms, start of the space shooting section, level `BC-S000_STE_A020.xxx`) is 668 ms "other": the game's threads, not the renderer.
- Its picture `hitch_005315.bmp` shows that scene.

### Hitch fixes from the [hitch] lines (2026-11-30)
With the logging above, an episode 1 replay (30 fps, Story Mode on as in the user's asura.ini) showed what the large hitches were.

**Freezes of 0.7-1.3 s in Story Mode's script hook (fixed).** These were at episode 1's start and at the start of its space battle (level `BC-S000_STE_A020`). `[hitch]` put them under `other`, the game's own threads. The guest-thread sampler showed the main thread inside `ProcessEvent` (vtable slot +252) the whole time.
- `ASURA_MONSAMPLE=1` now also names the host function each running thread is in. It briefly suspends the thread and looks the address up in `asura.map` (`host_function_name`). Static functions aren't in the map, so they show as the nearest public name before them, often `strlen`.
- `ue_event_stats` counts script events and the hook's own host time for `[hitch]` (`events=`, `hookms=`). `ASURA_PEPROF=1` splits that time by section of the hook.
- Two causes:
  1. **The name table scan.** `ue_name` found the game's name table (GNames) by scanning all of guest memory, about 1 s. That ran at startup, and again whenever the table moved: the game reallocates it as names are added, and the space battle is one such point. The table's TArray header was meant to be found once so a move costs nothing, but the search required the header's count to be at least the count found by walking the array. That walk runs on through empty slots, so the search never matched. Fixed: the condition is reversed, and the header's address (832A9C58 in this executable) is tried first and checked against the "None" entry (`try_names_header`, `ASURA_UENAMESARR`). With the header known, a mismatch just returns no name; there is no rescan.
  2. **`readable()` and VirtualQuery.** Invincibility's `player_health` runs on every event for the player, with about five `readable()` checks each. Each was a `VirtualQuery`, and in the game's large heap blocks one call took hundreds of microseconds, because Windows works out the size of the whole run of pages. That was 355-424 ms of a frame at a level load (`[peprof] health=`). Fixed: `readable()` keeps its answer per page, per thread, until guest memory is next freed. `kernel.cpp`'s `NtFreeVirtualMemory` bumps `g_guestFreeGen`; nothing else decommits guest memory.
- Result: the space battle's freeze is gone; no frame went over 39 ms from frame 1200 to 8100. The startup hitch went from 1000 ms to 317-434 ms, with the hook's own time down from 457 to 33 ms. What remains there is the game loading its first level, plus the first draws.

**The hold at the cut to Mithra, and most of the startup hitch: memexport (diagnosed here; reduced in the next section).**
- Runs that hit the hold (`logs\hitchfix5.log` frame 8291, 745 ms; `hitchfix7` frame 8292, 684 ms) drew 13,253 times in that frame, against about 1,800 normally, with 47 MB of new textures. In `hitchfix7` that frame copied 9.3 GB of vertex data through 146 ring switches.
- The startup hitch (frame ~1000, ~420 ms) does the same on a smaller scale: 3.35 GB in 55 switches, for only 20.7 MB of distinct streams (largest 4 MB).
- Counting the misses by reason (`[hitch] vbmissMB changed= mx= ring=`) put nearly all of them on memexport. The startup frame has 1,088 memexport draws, each writing the next 4 KB page of a buffer that the following draws read as a vertex stream.
- Streams are uploaded whole, so each page written forces the whole stream (up to 4 MB) to be copied again. Each memexport draw also reads its output back to guest memory at once (`mx_finish` maps `g_mxStage`), which waits for the GPU. That is 1,088 waits and about 1,000 full-stream copies in one frame.
- The fix would be to keep memexport output on the GPU and let later draws read it there (or upload only the pages written). That is a larger renderer change, left for later.

What changed on the way, all kept: they're correct, they cost nothing in normal frames, and they're checked by the regression replay below.
- **Vertex copies are reused across ring switches.** Each ring gets a serial when it is started over (`g_vbRingSerial`). A cached stream stays valid while its ring holds it, and a draw whose streams all sit in one ring binds that ring (`drawVbSrv`) and moves that ring's "finished" query after itself.
- **Rings are added instead of discarding a busy one.** Up to 8 (`[gfx] vertex ring N added`); `ASURA_VBRINGS=<n>` sets the starting count. Checked with 1: ring 2 was added at the title screen's heavy frame, and there were no discards after it.
- **Memexport writes invalidate only the streams they overlap.** Each write is kept per frame as {epoch, range}, merged with the previous one when they touch (`mx_wrote_since`), instead of every write invalidating everything.
- **New logging.** `[hitch]` carries `vbMB= vbswitch= vbdiscard= vbdistinctMB= vbbiggestMB=` and the miss split. `[vbring]` lines every 300 frames give the most vertex data in a frame (3-7 MB normally).

Regression (`logs\hitchfix9.log`, pictures every 450 frames): episode 1 to frame 8890 rendered correctly, including the space battle's particles. No frame went over 36 ms after startup, apart from single frames of 79 ms (3899) and 49 ms (7799). The Mithra hold didn't come up in that run.

**Texture batches.** Large textures (256 KB and up) convert their base level and big mips in row bands on a small worker pool (`par_rows`; `ASURA_TEXTHREADS=<n>`, 0 = inline). Heavy upload frames went from about 550 to 840 MB/s. The rest of that time is the per-texture upload call and texture creation on the render thread; moving uploads off it would be the next step.

### Memexport: range uploads and batched readbacks (2026-11-30)
The texture pool's copier (vs 32F7068C769B5B04, NOTES "Memexport: UE3 moves texture memory with the GPU") was behind the hold at the cut to Mithra and most of the startup hitch. Its translated HLSL (`ASURA_SHADERDUMP`) is a plain copy. Each point reads 64 bytes at its own index from one stream (`vfo[23] + vid * 64`, no other arithmetic) and exports them unchanged to `eA = index * c255 + c6`.

Two changes:
- **Range uploads.** A memexport draw uploads only the index range of its streams, not the whole stream. That is safe for this copier: it reads exactly its point's index. The instancing reason for whole-stream uploads (vertex = index mod instance size) doesn't apply. `ASURA_MXWHOLEVB=1` restores whole streams.
- **Batched readbacks.** Memexport draws append to one record buffer, and each record carries its draw's number in the batch: header dword 1, written by `mx_bind`, stored by `mx_put`. `mx_flush_pending` reads the records back once, applies them in order, and keeps each draw's write range and epoch for the vertex cache.

The batch is flushed:
- Before a resolve.
- Before reading a vertex stream, index buffer or texture that a pending draw may write (`mx_flush_if_overlaps`). The texture check comes before `get_texture`'s once-a-frame shortcut.
- Before any packet that may let the CPU see the GPU's work or reads memory. Exempt are register and constant writes, shader loads, draws, plain `EVENT_WRITE` (0x46), `INVALIDATE_STATE` (0x3B) and `INDIRECT_BUFFER` (0x3F). `WAIT_REG_MEM` (0x3C) flushes only if its condition isn't already met; the pool waits after every move.
- At 4,096 draws, or when the record estimate passes half of `kMxCap`.

Bounds and checks:
- What a pending draw may write comes from its constants (`mx_dst_bound`). The copier's index arithmetic, `r = (vertex + offset - c7.x) * c255.w` (then `+ c255.z`) and `element = r * c255.y + c6.y - 2^23`, is evaluated at the draw's first and last vertex, plus 0-4 elements, clamped to the count in `c6.w`. That needs `c255.x = 0`, so the base is `c6.x`.
- Any other memexport shader or constant pattern is applied straight after its draw, as before.
- Every flush checks that each draw wrote inside its bound (`[mx] bound missed`) and that no draw of the batch read what an earlier one wrote (`[mx] hazard`).
- `ASURA_MXSYNC=1` applies every draw at once, as before. `[mxrun]` every 300 frames gives draws, batches, hazards, and which packets or reads flushed (F0 resolve, F2 indices, F3 vertices, F4 textures).

Results (episode 1 replay, `logs\mxbatch9.log`):
- 13,314 memexport draws in 284 batches, with no hazards, bound misses or `WAIT_REG_MEM` timeouts.
- The cut to Mithra: 367 ms, from 684-745 ms. That frame had 25,922 draws; vertex data fell from 9.3 GB to 101 MB.
- The startup frame: 301 ms, from about 430 ms (about 1 s before today's fixes).
- Pictures every 450 frames were correct, including the pool-moved textures: no white ships.

What's left in that frame is mostly applying the records: each 4-byte word written is a 16-byte record, about 200 MB for 13,000 moves. Doing the copier's moves on the CPU, straight from the source data, would remove the GPU round trip entirely. It should run in a checking mode first (CPU result against the GPU records) before replacing anything.

### The texture pool's copier on the CPU (2026-11-30)
The copier (vs 32F7068C769B5B04) now runs on the CPU, with no draw, upload or readback (`mx_cpu_copier` in xenos.cpp). It is a port of the shader's translated HLSL, done in the same float steps:
1. Eight 8-byte fetches per point from fetch slot 95 at `stream + (index + offset) * 64 + k * 8`, swapped by the fetch's endian. Each becomes four 16-bit values reordered y, x, w, z.
2. `r = m0(c255.w, index + offset - c7.x)`, where `m0` is a multiply in which zero times anything is zero.
3. Two exports of four elements, at `eA = m0(r, c255.xyxx) + c6` and again at `r + c255.z`.

`mx_cpu_put` is `mx_flush` in C++: the formats, signed and integer packing, 16-bit floats rounded to nearest even, and the endian swaps. A draw of any other shape, such as a different stride or a point past the stream, still goes to the GPU.

Ordering: before reading its source, the copier applies any pending GPU memexport write that overlaps it, and it does the same for its destination before writing (`mx_flush_if_overlaps`). After writing, `mx_note_written` bumps the epoch and records the range, as a flush does for each draw.

`ASURA_MXCPU`:
- `on` (default): the copy happens on the CPU.
- `check`: the GPU still copies, and every flush compares its records with the CPU's for each draw: the final value and mask per word (`[mx] cpu check` lines, totals in `[mxrun]`).
- `off`: the copier stays on the GPU (batched as above).

Checked:
- `check` over an episode 1 replay (`logs\mxcpu_check.log`): all 2,478 copier draws matched the GPU's writes exactly.
- `on` (`logs\mxcpu_on1.log`, `mxcpu_on2.log`): pictures every 300-450 frames correct, including the moved textures. No hazards, bound misses or `WAIT_REG_MEM` timeouts.
- `mxcpu_on2` caught the heavy frame at the cut to Mithra: 265.8 ms (11,733 copier draws on the CPU that run), against 367 ms batched and 684-745 ms originally. Its time outside the draws fell from 210 to 18 ms.
- The startup frame is now 265 ms.

What's left in the Mithra frame:
- 186 ms in the draw calls. The frame draws about 10,000 newly streamed objects for the first time.
- 54 ms converting its 52 MB of new textures.

### QUIT GAME on the main menu (2026-11-30)
The main menu (NEW GAME, EPISODE MENU, OPTIONS, EXTRAS) is a Scaleform movie (`BCGFxUI_TitleMenu`, movie "TitleMenu.TitleMenu"). Its items and cursor live in the movie's ActionScript:
- No script property follows the selection.
- Moving the cursor sends only `OnSoundSelect` and `FilterButtonInput`. Key `0A73` is Down; holding the button repeats about every 7 frames.
- Down on EXTRAS wraps to NEW GAME.
- EXTRAS is a separate movie (`BCGFxUI_Collection`) with six fixed widgets.

A real fifth item would mean unpacking the compressed package that holds the movie, editing its ActionScript, and repacking. So the host adds the row (xenos.cpp `quitmenu_*`, xam.cpp, uescript.cpp):
- **When the menu counts as up:** judged per frame at the swap (`quitmenu_end_frame`). The frame must draw the NEW GAME label (156EA286 at y -0.0457) and no dialog panel (4213EBD9 at x -1.0008), and the title menu must report `bFinishSaveAndLoad` and `bEnableInput` (read in the script hook). Otherwise the label would show:
  - on PRESS START, whose bar sits near the menu rows;
  - over "Load successful" and the DLC check;
  - over the menu's own "Return to the title screen?" dialog. That dialog draws its own bar after the menu's, so only the frame's first two bar draws count.
- **Where the cursor is:** from the red highlight bar. It is two draws of vs 4213EBD9 with c9 = (-0.00086, y, 0, 1); y is the row's centre in NDC, -0.0949 - row * 0.0955 (found with `ASURA_DRAWVERTS` / `ASURA_DRAWVERTSC` on a traced frame). The script hook notes when the title menu ticks (`g_titleMenuTick`), so this only applies on the main menu.
- **Selecting it:** Down with the bar on EXTRAS (row 3), or Up with it on NEW GAME (row 0), selects QUIT GAME. That press is kept from the game until released, so the game's cursor stays on that row (`from` in xam.cpp).
- **While it is selected:**
  - the bar's two draws get c9.y for row 4, so the game's own bar and glow show on QUIT GAME;
  - the game's hint text (vs 156EA286, its box at c9 (-0.998, -0.657)) is left out;
  - the game sees no input. The direction back toward `from` (Up after coming from EXTRAS, Down after coming from NEW GAME) returns there. The other direction goes to the game, which wraps past its own end to the next row. B goes to the game, and A closes the game (WM_CLOSE, as closing the window).
- **The label and hint:** "QUIT GAME" in row 4 and "Quit the game." are drawn over the picture in Times New Roman (`quitmenu_picture`, under the Options overlay).
  - The label has a black outline, as the game's labels do: the game draws each label six times, four offset by about 0.26% of the screen height. Here the label is drawn at eight offsets of that size for the outline's coverage, then the text on top.
  - The hint, a single draw in the game, has no outline.
  - Both are English only for now.
- **Switches:** `ASURA_NOQUITMENU=1` turns it off. `ASURA_QMDEBUG=1` logs the menu's text and bar draws while QUIT GAME is selected.

Checked with scripted input (`logs\quit3`): EXTRAS -> QUIT GAME -> Up to EXTRAS -> QUIT GAME -> Down wraps to NEW GAME -> Up wraps to EXTRAS -> QUIT GAME -> A, and the game closed.

### Throne room screens flashing at 60 fps: occlusion queries answered on submission (2026-12-01)

The user's episode 1 run (F9 capture f9_37961, shots 038037/038040): the throne room's portrait screens (Olga, Deus) flashed brighter
and looked sharper for 2-3 frames every few seconds. Only at 60 fps, and only in some runs; never at 30, never with the F9 ring on.

The screens show three SceneCapture2DComponents (FrameRate 30, found with `ASURA_UEFIND=SceneCapture2DComponent`) rendered into
E88F000/E763000/E1FE000 (addresses move between runs). `ASURA_SURFLOGMEAN` (mean colour of each resolve into them) showed single
captures about 3% brighter, and the draw lists of those captures (`ASURA_SURFLOGDRAWS`) were missing objects: four 832001A1 draws, a
691C20A2 one, and two of the three ps-less 206273BC draws (UE3's occlusion boxes). UE3 does not reissue a query whose answer is still
pending and hides what it has not seen answered. The host answered each EVENT_WRITE_ZPD ("visible", 1000 samples) only when the GPU
thread reached the packet; at 60 fps that thread is often a frame behind, so the game sometimes read a capture's query before it was
answered and dropped the objects for that capture. Ruled out on the way: the screens' own draw (identical constants), the captures'
cameras and viewports, the post process (a stale c270 looked guilty: it only marks frames by what was drawn before), capture rate
(FrameRate 60 at runtime: the flashes went on).

Fix (gpu.cpp zpd_thread): a second thread follows the ring and the indirect buffers it calls as soon as the write pointer moves, tracks
RB_SAMPLE_COUNT_ADDR (type-0/1 writes and SET_CONSTANT to registers) and answers each EVENT_WRITE_ZPD at once (xenos.cpp
gpu_zpd_answer). The renderer answers only reports still marked 0xFFFFFEED when it gets there. Only a marked report is touched, under a
lock, count first: the first version cleared reports the other side had already answered, which read as 0 samples and made it worse.
Result: blips (one capture >1.2% brighter than both neighbours) 62 of 987 captures before, 0 of 874 after; on screen 15 before, 0 after.
`ASURA_NOZPDAHEAD=1` goes back to answering on the GPU thread.

Debug switches added for this (all off unless set; `ASURA_SURFLOG=<from>-<to>` frames counted from `ASURA_SHOTAFTERFILE`'s file):
`[surfbind]` binds of resolved surfaces and resolves in the window; `ASURA_SURFLOGVS=<vs hashes>` those draws' constants (`[svc]`,
`ASURA_SURFLOGPSALL` for all of them); `ASURA_SURFLOGDRAWS` every draw with shaders, target, viewport and c270 (`[sdraw]`);
`ASURA_SURFLOGLDC` constant loads from memory; `ASURA_SURFLOGMEAN=<bases>` resolve means; `ASURA_CONSTWATCH` now also in the window;
`ASURA_FORCECONST=<reg>=<float>` pins a constant component; `ASURA_FINDPAT=<hex>` searches guest memory; `ASURA_UEFIND=<class>` lists
UE3 objects of a class with their float/int/bool properties (`ASURA_UEFINDSET=<prop>=<float>`, `ASURA_UEFINDSETBOOL=<prop>` to change them);
`ASURA_SHOTRINGAT=+N` (N frames after the `ASURA_SHOTAFTERFILE` file); `ASURA_SURFOFFLOG`.

### Texture change checks, render-scale surface mips, image-quality findings (2026-12-01)

Performance: every bound texture was re-hashed almost fully each frame to spot guest writes (up to 38 ms in texture-heavy scenes).
Textures over 32 KB now get a sparse hash (8 bytes in every 512) each frame and a full hash once every 64 frames, staggered by address.
Episode 1 replay: late frames 422 -> 133, texture phase 3.16 -> 1.69 ms a frame. `ASURA_FULLTEXHASH=1` restores the full check.

Surface mips: at render scale > 1 the game's downsample passes (bloom, glare, motion/depth blur) tap a 2x surface at 1x offsets and
skip pixels. Resolved colour surfaces at scale > 1 carry 1 + log2(scale) mips, regenerated after a resolve when sampled; linear reads
may use them (trilinear), point reads take the nearest level, so a pass that shrinks the surface reads the 2x2 average of each 1x texel.
Small effect on what the user reported. `ASURA_NOSURFMIPS=1` off, `ASURA_NOSURFMIPPOINT=1` linear only, `ASURA_SURFMIPDBG=1/2`.

What the "noisy distant detail" is (Xenia shows the same): the final composite (ps 0C21C8EC72734488 in episode 1) blends each pixel
between the full-res scene and a half-res blurred copy (B130000, built by ps 7659953C7D36BEC5 from depth bands and a velocity buffer,
then blurred again by FD7D1B6E); distant areas lean on the copy, whose few taps turn thin bright lines into vertical dashes.
`ASURA_PSREPLACE=<ps hash>|<text>|<replacement>[^...]` edits a translated shader; replacing `s1=r3.xxzy, s2=r2.wwww` with
`s2=(1.0).xxxx` in that composite shows the full-res scene only (sharp wall). The bigger issue on the user's machine: resscale 2 with a
1440p output is no supersampling at all and FXAA can't stop thin lines and lights shimmering (episode 22 opening;
replays\ep22_open.txt, out of git, plays the menu path from the completed save). resscale 4 held 60 fps in that pan, ~33 fps after.
MSAA: see the next section.

Also: `ASURA_FILTERLOG=1` logs each texture's filter, LOD range and bias ([filter]; large positive biases are UE3 fading in newly
streamed mips over 1-4 s, always ending at 0); `ASURA_MIPLOG=1`; `ASURA_LODBIAS=<f>` adds to every sampler's bias; surface dumps
(`ASURA_DUMPFRAME`) copy the top level of mip-mapped surfaces (they failed silently before).

### MSAA (2026-12-01)

`msaa = 0/2/4/8` in asura.ini, the launcher and the Options menu (restart), `ASURA_MSAA=n` by hand. Each EDRAM target (`Rt`) wider
than 960 gets a multisampled twin (xenos.cpp ms_*), created on first use and only 720 guest rows tall (the host targets are allocated
for 10 MB of EDRAM: 2048 rows for the 720-row scene; a twin that size at 2x/4x would be 335 MB). `Rt::ms` says which copy is newer.
- issue_draw: colour with depth, depth into a target that already has a twin (the z-prepass), or colour onto a twin holding newer
  samples go to the twins if the scissor stays inside 720 rows; ms_ready fills a twin from the single-sample target first when that
  is newer. Other draws use the single-sample targets after ms_resolve.
- ms_resolve before anything reads a target: do_resolve's blits, sync_depth_alias, sync_color_alias. Colour: a shader average (sizes
  differ, so no ResolveSubresource). Depth: sample 0 through SV_Depth, stencil rebuilt with 8 bit-masked passes (D3D11.0 can't write
  stencil from a shader). Whole overwrites of the single-sample target (aliasing carries) mark the twin stale (ms_stale).
- Clears (fast_clear, stencil clears, depth_clear_rects, resolve clears) go to both copies (rt_clear_color, rt_clear_ds); a full clear
  of both makes them equal again, so a cleared frame starts without copying.
- `[msaa]` every 600 frames: draws to twins / single-sample / too tall, resolves and fills per frame. gpuprof marks "msaa resolve/fill".
Checked: episode 22 opening and episode 1 replay (30,000 frames) at scale 2 + 4x, 60 fps, no visible errors (crowd shadows, throne room);
most scene draws reach the twins (57-560 a frame), 2-7 resolves and 0-4 fills a frame. Edge pixels with blended values in the scene
buffer (B700000) 18% -> 33%. At scale 3 + 4x the GPU cost is about the same as without (16.8 ms a frame both ways in episode 22's
first cutscene); video memory +920 MB. MSAA smooths geometry edges only: shading, textures and the game's half-res post effects are
untouched, so thin lights and texture detail still shimmer. Possible next steps: one stencil pass with SV_StencilRef where supported,
resolving only the rows a frame drew.

### Test sessions: test_play.cmd and tools\play_report.cmd (2026-12-01)

`test_play.cmd` (repo root): plays with asura.ini's settings from the completed save (every episode open), `--log` plus
`ASURA_GPUPROF=1`, pad recorded to `replays\play_<stamp>.txt` (replay a spot with `ASURA_INPUTPLAY`), log `logs\play_<stamp>.log`.
F9 after a visual bug saves the last 150 frames (pictures and draw lists) to `host\build\_debug_capture\f9_<frame>\`; hitches over
150 ms save a picture to `_debug_capture\hitches\`. `tools\play_report.cmd [log]` (default the newest play log, also written as
`<log>_report.txt`): [perf] windows below target, [hitch] frames by cause (game thread / draw submission / GPU-present / uploads /
compiles) with the 25 worst, [gpuprof] windows above 90% of the frame budget with their top passes, video memory, MSAA use, and the
session's F9 folders. On the episode 1 MSAA replay it showed 57 late frames, 49 of them in the game's own code at loads; the worst is
a 1068 ms stall at frame 18459 (game thread), still to look at.

### Episode 7-9 follow-ups (2026-12-04)

- Bloom grid (the user: glows, episode 1's distant explosions): the quarter-size bloom buffer is stored at render scale as scale x scale
  blocks of near-equal texels, and the hardware's bilinear magnification only blended across the seams between blocks, so a glow
  ring came out in visible steps (logs\ep1_base frame 9000). Now a linear-magnified read of a render-scale surface (tfi.z = scale,
  bind_tex) that magnifies on the console (a host pixel covers < 3/4 of a guest texel) is blended on the guest grid with gridlerp,
  as the console filters it; 1:1 and minifying reads keep the hardware path. Pixel shaders without loops only. `ASURA_MAGHW=1`
  restores the old filter. Changing the shader text recompiles ~11,700 shaders once (pswarm, about 9 minutes in the background).
  Checked only by eye on later frames (logs\mag9: smooth beam and explosion glows); replays drift after the change, so no exact A/B.
- `ASURA_NOLETTERBOX=1` (experimental): cinematics fill the screen. After each Camera.UpdateCamera event (BCPlayerCamera;
  bConstrainAspectRatio at +0x468, mask 0x40000000) the flag is cleared, so the view keeps the screen's aspect: the same horizontal
  view, more above and below. logs\ep1_nobars: episode 1's opening cinematic full screen, nothing missing at the edges. Not checked:
  later cinematics framed tightly for 2.35:1 (crew or set edges may show).
- `ASURA_SHADOWHIRES=1` (experimental): shadow maps are already rendered at render scale, but UE3's filter (point taps at texel
  offsets blended with getWeights) steps on the console's texel grid. With the switch, textures read with getWeights get
  tfi = 1 / (guest size x scale), so taps and weights step on the host grid (TexUse::weights). No breakage seen in logs\ep1_shadow;
  not yet compared side by side at full output size.
- Cinematic captures independent of frame drift: `ASURA_SHOTFILES="<file text>:<from>-<to>;..."` saves every frame (with
  ASURA_SHOTDIR, ASURA_SHOTEVERY=1) in windows counted from each cinematic package's first open; `[shotfiles]` log lines give the
  frames. Episode 9's run (the user piloting after the recording's first 60 s picked the episode; logs\ep9pilot) used
  `BC-S080_STE_A0050-0050:0-200;BC-S080_STE_B0090-0090:0-150;BC-S080_STE_B0090-0090:1880-2100;BC-S080_STE_B0130-0131:0-1200`.
  Autopilot (ASURA_AUTOPILOT) now holds LB (lock-on, let go 0.2 s every 2 s; ASURA_AUTOPILOTNOLB=1 to drop) and raises the Burst
  gauge to 99% only (the game must fill it itself for the BURST to trigger, the user); it still got stuck in a corner in episode 9.
- Glass pillar, A0050 (f9_9811): the foreground pillar is blurred for the first frames of the cinematic, then sharp: 15 frames in
  the user's runs, 3 in an autopilot run, while the "can't skip yet" icon shows. Load-timing dependent, so the game's depth of field
  settling as the cinematic loads (like 3:35 in episode 1 above), not a renderer error. B0090 (f9_37017): the pillar turns darker
  and sharper 58 frames after the package opens in both the user's runs (36925 and 25984): scripted, the cinematic's own change.
- Tube lightning, B0090 (f9_38973): reproduced at 27979 (logs\ep9pilot): for one frame the orb and the part of the lightning
  behind the tube's glass vanish, cut along the glass edge, while the part outside stays: the glass is drawn over the lightning.
  Random frames (38853, 38857 in the user's first run). The F9 draw lists don't record enough (no blend/depth state) to tell
  which draw does it; next step a fuller per-draw record or a traced bad frame.
- Distant-ship flicker (B0130-0131, f9_59454/59689/60472): reproduced (logs\ep9pilot ~47720): the ships' lit areas change every
  other frame; the draw lists show their light passes alternating (4 then 2 light constant sets). Not occlusion queries (always
  answered visible). Open: whether the 60 fps mode causes it (a 30 fps pass through B0130 is the test).
  30 fps pass done (logs\ep9pilot30; the smoke shot is 28280-28352 there, 47660-47754 in logs\ep9pilot, ~2.6 s both): the
  every-other-frame detector (alt.ps1) finds no steady alternation on the ships at either rate; its strongest hits are the
  explosion and beam at the shot's end. The user says it is the ships' textures that flicker, not their lighting, and that it
  also shows briefly at the start of episode 9 (f9_13273, ships ~13130-13222). Not pinned down by image diffs yet.
  The user saw it in the 30 fps run too: not the 60 fps mode. The draw lists show the mechanism: in f9_60472 frames alternate
  1697 / 2736 draws; the long frames add an extra pass over the ships (vs 69987853, 4 passes per mesh) whose slot 0 is the fixed
  texture 006E8000, while the short frames' ship passes sample the resolved target 0BE31000. Same kind of alternation at the end
  of A0040-0041 (~570 / ~365 draws, many objects drawn twice on the long frames; f9_9811 9572-9645), irregular rather than
  strictly every other frame. Occlusion ruled out by test: logs\occ_default, occ_noahead (ASURA_NOZPDAHEAD), occ_real
  (ASURA_OCCLUSION) all alternate alike (77/76/81 of 240 frames). Repro without piloting: replay + autopilot,
  ASURA_SHOTAFTERFILE=BC-S080_STE_A0050-0050 ASURA_SHOTRINGAT=+1 (3 minutes).
  The user: no flicker on real hardware, so it is ours. Traced (logs\occ_trace, ASURA_DUMPFRAME=+400 ASURA_DUMPCOUNT=8 after
  A0040-0041, frames 6463-6470): a "long" frame holds a second, complete render of the scene first (its own shadows, lighting,
  ships with the 1x1 default 006E8000 in slot 0), copied into a 960x544 surface resolved to DBCC000; then the main render, the
  same as in a "short" frame. DBCC000 is not sampled in the traced frames, and one-frame image changes in occ_default do not line
  up with the short frames, so the skipped extra render may not be what is seen. Guess: a scene capture with a frame-rate limit
  that our frame timing sometimes fails. Next: the user's F9 capture at the moment the flicker shows (start of episode 9).
  ASURA_SCRIPTLOG with filter "light": no light toggled by script per tick (Matinee-driven BCDirectionalLightMovable_4..7).
  The user's capture f9_5762 (episode 9 opening credits, A0020-0021 about 51 s in; circled ship near 440-700,690-940 in the
  1920x1080 ring): the draw lists are identical frame to frame (1299 draws, same textures, texflip finds nothing), yet the ship's
  fine detail and its small orange lights shimmer, the frame difference alternating big/small (5661, 5663 big). So it is in how
  things are sampled or resolved, not in what is drawn. The user's settings: resscale 4, msaa 8, aa 2, texfilter 6 (16x aniso),
  outres 1440. Next: A/B those settings at this shot.
  A/B done (logs\sshim_base, sshim_tex0, sshim_aa0, sshim_msaa0, sshim_res1; ASURA_SHOTRINGAT=+53s, the new seconds trigger,
  catches the shot): no setting changes it. Aligning consecutive frames (scratchpad align.ps1: best quarter-pixel shift, residual)
  shows the detail itself steady (residual ~1.2-1.5 everywhere) but the whole view moving in jumps: ~2 px up on some frames, ~2 px
  right on others, ~0 between. The camera matrix (ASURA_VCONSTLOG=32B8D7F0 logs vertex constants c0-c11 once per frame) has
  pitch and yaw in exact multiples of 4 rotator units (2456, 2452, 2448...). Cause: UE3 takes sine/cosine from GMath's 16384-entry
  table (83297C58) indexed by angle >> 2, and the camera rotator round-trips through such a matrix, so the view snaps to 4 units
  (0.022 deg); this shot's telephoto lens (~6 deg vertical field) makes that ~3.5 px at 1080p. The same code runs on the console,
  where 720p and a softer picture hide it more. Fix (hooks.cpp): FRotationTranslationMatrix sub_82265830 and FInverseRotationMatrix
  sub_82301B68 (the view rotation) reimplemented with exact sine/cosine; ASURA_TABLETRIG keeps the table, ASURA_TRIGCHECK compares
  the table-driven reimplementations with the originals (0 mismatches in 20000 / 5000 calls). With it the camera turns 1 unit per
  frame (logs\vconst_exact) and the ships move evenly (logs\sshim_exact 5330-5346: 0.25-1 px x, 0.5-1.25 px y every frame).
  Left on the table: FScaleRotationTranslationMatrix sub_8237DC28, the actor LocalToWorld sub_82300840, and inlined lookups
  (sub_825D87D0, sub_822338A8, sub_82278D70, others), so objects that themselves turn slowly still step.
  The user, with that build: not fixed (f9_2689, episode 9), and the same in episode 1's first gameplay (f9_5926, Gohma ships:
  the bumps near their rears). So the camera steps were real but not this. Repro without piloting: replays\play_20261204_185359.txt
  (test_play.cmd setup), ASURA_SHOTAFTERFILE=BC-S000_L01_BGS_01 ASURA_SHOTRINGAT=+9s (the user's F9 moment; 2 minutes).
  What flickers: on nearly still ships, bright crescents on the bumps and grey glints in the hull's pores turn on and off for
  single frames; the worst pixels drop dark for a frame in bursts. Measured as one-frame pops (pixels spiking > 25 luma against both
  neighbours) in the bottom-left ships (40,780 360x290), median per frame: base 113, ASURA_DEPTH32 82, ASURA_RESSCALE=1 101, 2 116,
  ASURA_ZEQUAL=always 117 / ge 106 / le 123 (new experiment switch: depth EQUAL passes use that test), c10.xy zeroed
  (ASURA_FORCECONST=40=0,41=0; c10 = +-1/2560,+-1/1440 alternating per frame) 115. ASURA_PSNAN=1 (new: NaN/inf pixel shader
  colours drawn magenta): none. Ruled out so far: depth precision, depth-equal light passes, render scale, that alternating
  constant, NaN/inf. The textures are plain DXT1/DXT5 (traced frame logs\g1_trace). Not yet tried: which draw (shader) makes the
  pops, shadow-map bias/filtering, dynamic lights from explosions.
  Tool: scratchpad texflip.ps1 (per-draw texture changes between frames in a draws_*.txt).
  Isolation, round 2 (2026-12-04): the luma "pops" count above was misleading (it mostly counted the clouds and red embers
  around the ships, and red changes barely move luma), so the conclusions drawn from it are void. Better tool: scratchpad heat.ps1,
  a per-pixel map of one-frame change |C_i - (C_i-1 + C_i+1)/2| averaged over 40 ring frames. On the user's f9_5926 it lights up
  every Gohma (their lava-glow bumps and the grey pores of the hull), while the gold ships stay calm. Each Gohma is three passes
  over the same 46 meshes: ps 9EAFA85690D4479C (hull band), A9562CEBA5BFDBAA (body), 74FC3FB6579F6B89 (the bumps, a lava
  material with panning UVs c259/c265/c266, UV distortion from texture 2, specular through log2/exp2). ASURA_TINTPS on all three
  makes the ships flat and calm, so the flicker is in their shading, not in their edges or in what covers them. All of their
  textures are small DXT1 (32-128 px). The heat map stays the same with: ASURA_LODBIAS=1, RESSCALE 1, MSAA 0, AA 0, TEXFILTER 0,
  DEPTH32, c10 jitter zeroed, the lava panners frozen inside 74FC (ASURA_PSREPLACE with the constants as literals), and its
  distance threshold c275.x forced (logs\g1_lod1, g1_res1, g1_msaa0, g1_aa0, g1_tex0, g1_d32, g1_nojit, g1_freeze, g1_c275).
  The constants step evenly every frame (ASURA_CONSTLOG for 74FC and A956: panners 1/60 per frame, 46 draws every frame), and the
  game time is even. So nothing found yet that we do differently: it looks like the shading's own aliasing as the ships drift
  ~0.25 px a frame. Settled by the user: Xenia shows it too, and so does the game on an Xbox Series X (backward compatibility),
  so it is the original game's shimmer, not ours; set aside (2026-12-04). The Gohma texture filtering was checked as well
  (ASURA_FILTERLOG: bilinear, full mip chains). The camera-step fix above (exact trig) stays: those steps were real. ASURA_CONSTLOG now prints 7 significant digits. The ASURA_SLOMO experiment (mftb routed through the host)
  did not slow the world and is removed.

### Episode 1 opening: one-frame phantom ships and the blur over Asura's face (fixed 2026-12-05)

The user's capture f9_5104 (episode 1's opening cinematic, BC-S000_STE_A0010-0012; replay replays\play_20261204_222923.txt,
ASURA_SHOTAFTERFILE=BC-S000_STE_A0010-0012 ASURA_SHOTRINGAT=+28s ASURA_SHOTRING=300): ships that show for one frame where none
should be (4989, 5029), and a smear over Asura's face and shoulder as a ship passes behind him (5040-5041). Two separate causes.

- Phantom ships: the fly-by ships are InterpActors (Physics 7, PHYS_Interpolating) on InterpTrackMove curves baked at 30 keys a
  second (450 keys over 15 s). Between shots a ship teleports from one key to the next (InterpActor_27: (16473,-1475) to
  (49893,27109) in one key). At 30 fps the game samples on the keys; at 60 fps every other frame lands halfway, so the ship is
  drawn once midway along the jump, turned partway, in view of the shot. Fix (hooks.cpp, matinee_hold_cut in a hook of
  InterpTrackMove::GetLocationAtTime, sub_824EC130, vtable slot 102): when the time falls inside a key interval of at most 0.05 s
  whose position step (over 1000 units) or rotation step (over 20 degrees) is more than 3x the steps before and after it, the
  earlier key is used, as at 30 fps. PosTrack points at +104 (count +108), EulerTrack at +120 (count +124), 44 bytes a point.
  `ASURA_NOMATINEEHOLD=1` turns it off. Checked (logs\p_hold1, p_fix1 against p_ring1): 36 holds in the shot, the extra ships at
  p_ring1 5013 and 5053 are gone, the ships that belong there stay.
  How it was found: matinee visibility tracks only toggle emitters here; movement tracks do nothing in UpdateTrack (slot 87 empty)
  and the actors move in their own tick. ASURA_ACTORWATCH (below) showed the ships jumping in two-frame steps.
- Face smear: ship velocity written over Asura in UE3's motion blur velocity buffer (vs CFCD27AD, quarter size 640x360,
  colour 0x658), which is depth-tested (GEQUAL) against a half-size depth built by vs 5F992D23 / ps 33B323845EA49E84 (min of 4
  full-res depth taps, oDepth) as a rectangle-list draw. Our rectangle-list geometry shader emitted the strip A, C, B, D (C the
  right-angle corner): its second triangle (C,B,D) left out the quarter of every rectangle between A, D and the centre. So a wedge
  of that depth stayed 0 (far), from the centre to the right edge, and the ships' velocity drew over Asura there (ASURA_SKIPVS=
  CFCD27AD removed the smear; ASURA_DEPTHPROBEDUMP showed the wedge). Now C, A, B, D: triangles (C,A,B) and (A,B,D). This applies
  to every rectangle-list draw the game makes outside the clear and resolve paths (several post-process passes a frame), which
  all lost that quarter before. Checked (logs\p_fix1 5043-5054): the face stays sharp as the ship passes behind.
- New debug switches: `ASURA_VISLOG` (Matinee visibility changes, each movement track's keys once, the holds), `ASURA_TRACKDUMP=
  +<frames>` (every InterpTrack* class with its vtable; ASURA_TRACKDUMPCLASS for other classes), `ASURA_ACTORWATCH=+<frames>,<count>`
  (every actor's Location, bHidden, Physics, Base changes per frame), `ASURA_STATELOG=<vs hash>[,...]` (render-target, depth and
  blend state per draw, viewport z, ps c511), `ASURA_DEPTHPROBE=x,y` (in traced frames, the depth value at a host pixel after each
  draw) with `ASURA_DEPTHPROBEDUMP=<vs hash>` (the depth target's top 1280x720 as a BMP after that shader's draws),
  `ASURA_VCONSTLOG=<vs>:all` (every draw's c0-c11 with its index count).

### Episode 9-14 report: performance, streaming, queries, sound settings (2026-12-20)

From the user's captures of the 2026-12-12 sessions (settings: scale 4, MSAA 8x, 60 fps). Replays: play_20261212_161607 (hot springs), _155531 (episode 9), _165818 (12), _171708 (13), _173348 (14).

- **Full-screen passes.** The episode 10 hot springs spent 53 ms of GPU time a frame, mostly on resolving, carrying and refilling whole targets. Changes in xenos.cpp: the GPU's own resolve for large areas (`ms_hw_resolve`; `ASURA_MSHWRESOLVE=0` for the shader); carries between formats stop at the last row any draw reached (`note_rows`, logged as `[rows]`; `ASURA_ALIASFULL=1` for all 2,048); D3D's clear rectangles (vs 25E777FC) are measured by their vertices, not their 8192-row scissor; formats 2/10 and 3/12 share a target (`rt_fmt`; `ASURA_RTSPLIT=1` for two); guest depth resolves read the twin directly (`ASURA_MSDEPTHDIRECT=0`). Same replay at frame 5,404: 50.7 ms, now 39.5. `ASURA_MSLOG=<frame>[,<count>]` lists a frame's resolves, fills and screen-sized draws with their causes.
- **Texture pool.** The game reserves 160 MB for streamed textures. It ran full in episodes 9 and 13, so mips kept swapping (columns changing every 5 frames, ground sharpening late). Now 352 MB (`ASURA_TEXPOOL=<MB>`, 0 = the game's); no session had used more than 241 of the 512 MB.
- **Occlusion queries** are answered at once as visible (hook of sub_8299FAF8). Unanswered ones made the game hide glows and lights for a few frames, and sub_828D1480 waited for the GPU. `ASURA_QUERYFENCE=1` for the old way; `[query]` counts them.
- **Magnified low-resolution surfaces** (bloom, depth of field) are read with a cubic filter instead of bilinear (`ASURA_MAGCUBIC=0`), and shadow filtering steps on the host's texels (`ASURA_SHADOWHIRES=0`).
- **Choice menus** (BCSeqAct_ButtonDivergence) are the player's: the QTE skip leaves them alone, and a burst gauge filled by ASURA_BURSTSTART is put back to the game's value while one is open, since the BURST prompt it raised blocked the hot springs menu.
- **Sound volumes** (`volmusic`, `volvoice`, `volsfx`, 0-100): hook of ParseSoundClasses (sub_82409560) scales the 36 sound classes' volumes; BGM classes are music, Voice* and MovieVoice voices, the rest effects. `ASURA_VOLLOG=1` lists them. `burststart` (0-99) is ASURA_BURSTSTART as a setting.
- **Golden ships** (f9_3388, f9_18312 and others): what blinks is the ship's own highlight. No shadow map is drawn in the shot, the passes and their inputs are the same every frame, and it stays with 32-bit depth, SHADOWHIRES=0 and ASURA_ZEQUAL=always. Same behaviour as the Gohma shimmer above, which the original has; to be compared on hardware.
- **Smoke trail** (f9_34408): the trail is two crossed ribbons whose oldest pieces are removed, which leaves a square cut end. Also to be compared on hardware.
- **Energy stream** (f9_44699, episode 13, BC-S140_STE_B0110-0110; fixed 2026-12-20, see below): all of the effect's emitters stop being drawn in one frame, about 1,255 frames after that file opens, and come back 2 frames before the cut. Same with the queries answered at once, so it isn't the occlusion test.
- **Checked**: hot springs menu (logs\bath5, bath6); episode 13's ground (f9_45735): the user's capture jumps at +48 and +70 frames after BC-S140_STE_B0130-0131 opens (4.64 and 0.76 mean change against about 0.2), the new run has no jump and full detail from the first frame (logs\ep13p). **Not checked**: episode 9 (columns, tube lightning, floor lights; the replay and the autopilot both stay in the second fight) and episode 11's light trail (f9_20024).
- **Test runs**: start replays one at a time (two starting together load slower and the menu presses miss). Two can then run side by side if the second has its own `ASURA_ROOT`. ASURA_SHOTRANGES separates ranges with `;`. The autopilot played episode 13 up to BC-S140_STE_B0140 by itself in 13 minutes with ASURA_INVINCIBLE=1.
- **Energy stream, traced further (2026-12-20)**: the effect is FX_140_B101_BlafmaerBeamLoop00 on BCEmitter_21, attached (Base) to BCSkeletalMeshActor_5, which the cutscene parks far away while hidden (VISLOG). The same at 30 fps (logs\ep13s30), so not the frame rate. Its bounds at the shot's start run from z -1,092,000 to -222,000 (the emitter instances' location z -1,052,561), so the frustum test culls it every frame (logs\ep13w60, ASURA_DISTDUMP=+1100,1450 with ASURA_DISTONLY); its LastRenderTime (+464) stops, and after about a second the particle system stops (SecondsBeforeInactive), which is when the core vanishes (file +1257 frames). At file +1142 the actor moves to (30,401,4147) with its base (logs\ep13x60, ASURA_ACTORWATCH), but the bounds stay far.
- **Energy stream, cause and fix (2026-12-20)**: every view in the shot was built as a camera cut. PlayerController.bCameraCut (+888, 0x00040000) is set by a director track when it switches the camera (sub_824F0760) and cleared by the engine's tick at the end of the frame (sub_8241ED48); sub_825B3748 passes it to FSceneView (+1272), and sub_8273E040 then sets view+3912 |= 0x09000000 (ignore the occlusion queries). So nothing is surely visible, sub_82740AB8 doesn't stamp LastRenderTime, and particle systems sleep after SecondsBeforeInactive. Here two cutscenes run at once and take the camera from each other every frame (logs\ep13dir, ASURA_DIRLOG): SeqAct_Interp_0 (the prompt's scene) isn't stopped when the prompt succeeds at file +946, runs to its end at +1074 and starts the 1 s loop SeqAct_Interp_1, beside Interp_2 (+948) and Interp_28 (+1188). Fix (hooks.cpp, sub_82721FF0): in a run of frames flagged as cuts only the first counts; the engine's own test (sub_8273D000, a camera jump or turn) finds the later cuts. Checked: the stream stays until the cut to the desert (logs\ep13fx, ep13dir). ASURA_CAMCUTEVERYFRAME=1 restores the old way. Open: whether the console also leaves Interp_0 running; both our runs and the user's passed that prompt with qteskip, which fires only the "Success" link.
- New debug switches: ASURA_VIEWLOG, ASURA_DIRLOG, ASURA_CAMCUTLOG (all +<from>,<count> frames after ASURA_SHOTAFTERFILE's file), ASURA_VIEWWATCH=<writes>[,+<from>] (who writes view+3912).
- New debug switches: `ASURA_PSCWATCH=+<frames>,<count>` (every ParticleSystemComponent's flags, emitters, bounds, drawn or not; needs ASURA_SHOTAFTERFILE), `ASURA_OCCSTAT=1` (occlusion answers per 60 frames: occluded, visible for sure, unsure and why), `ASURA_OCCWATCH=<template text>`, `ASURA_DISTONLY=<template text>` (limits ASURA_DISTDUMP, which now takes `+first,last` after ASURA_SHOTAFTERFILE's file).
- **Fixed**: after a level unloads, the host's QTE answer code probed the freed QTE judge on every input poll; each probe faulted and wrote a crash report to the log (twice a frame, thousands per session, e.g. 7,050 in logs\ep13e). It now forgets the judge once it is gone (hooks.cpp qte_judge, cached page check). Checked: no exceptions in logs\ep13fx and ep13dir.

### RecompLauncher: achievements, setup step, data folder (2026-12-20)

`recomplauncher.json` (repo root, copied to the top of the package by make_release.ps1) follows https://github.com/elripalda/RecompLauncher docs\DEVELOPERS.md and the schema it names. Title ID 43430817, disc CRC32 3B0B4353.

- **Data folder.** With `RECOMPLAUNCHER_DATA` set, data_root() (kfile.cpp, setup.cpp, launcher.cpp) is that folder; `ASURA_ROOT` still wins. Files that ship (shader_manifest.txt, assets\) are then read from the exe's folder too.
- **Setup step.** `asura.exe --prepare --game=<iso> [--dlc1=..5=]` (main.cpp run_prepare) runs `asura_setup.exe --prepare` (setup.cpp run_prepare), then builds the shader index. Prints `progress`, `wrong-input` and the reason of a failure last. Without --game (the player's copy is gone) it rebuilds the program from private\default.xex. 103 s with all DLC on an SSD; 0.1 s when there is nothing to do.
- **Achievements** (achievements.cpp; library in thirdparty\recompachievements, RecompAchievements 3b95f14, without its RetroAchievements part). The names come from the XDBF resource "43430817" in the image (XACH, XSTR). The game's BCSaveParam.OnGetTrophy ends in XGIUserWriteAchievements: XMsgStartIORequest app FB, msg 000B0008, {count, array of {user, id}}. BCSaveParam.LoadTrophy and IsLockTrophy compare with the console's list (UE3 ReadAchievements, XamUserCreateAchievementEnumerator, item 0x24 bytes), which used to be empty: with an empty list the game never wrote one (none in 382 logs). It gets the real list now, in the game's language.
- **Unlock file:** `<data root>\achievements\43430817.toml`, ReXGlue's format. RecompLauncher's Reset looks for that file and sets it aside.
- **Casual:** Story Mode (either part), burststart above 0, or a test run (ASURA_AUTOPILOT, INPUTPLAY, SAVESEED). The save is read only at start, but what it has already earned is written about 11 s later, when the menu opens, so `save_loaded` is sent again before any unlock that comes before the first episode starts.
- **Restart from Options:** the launcher takes the game as closed when the process it started ends. Under it, the old process stays, stopped and paged out (0 MB), until the new one ends, and passes its exit code on (options.cpp hold_for).
- **Under the launcher** (`RECOMPLAUNCHER` set): no message boxes for a missing setup (exit code 4) or a crash (exit code 3); the crash report is a .log, which the launcher shows. `RECOMPLAUNCHER_MODE=bigpicture` starts full screen; `--fullscreen` and `--windowed` set it anywhere.
- **Testing:** `RL_ACH_TEST=1` without the launcher writes rl_achievements_test.log. `ASURA_OPTIONSTEST=restart` presses Restart once at the title.
- **Checked with a stand-in launcher** (2026-12-20; a script that opens the pipe and sets the launcher's environment, not the real program): 45 listed, unlocks from a completed save (35-38, Casual), an unlock in play (41, episode 10's replay), a repeat ignored, unlocks reported as earlier on the next start, Restart from Options, exit codes 3 and 4, big-picture and --windowed. `ASURA_ACHEMPTY=1` serves the empty list as before, for comparisons.
- **A new save in a test run:** once a save exists the title opens on EPISODE MENU, and after PLAY the game waits on a choice that needs Up before A.
- **Version stamp:** rc.exe has no `__has_include`, so version.rc always said "dev" and make_release.ps1 stopped at its own check. generated\build_version.h now always exists (empty for ordinary builds) and version.rc depends on version.h.

### Fights that wait for the Burst gauge (2026-12-23, player report "episode 16 glitch")

Some fights bring enemies back until the Burst gauge reaches a level (Kismet `BCSeqEvent_ModifyMantraGauge`). The game sends that event only when the gauge's whole-number value changes (`BCPawn_Player.SetMantraGaugeVal`), so episode 16's corridor (BC-S180_L07, needs 100%) never ended when entered with a full gauge. The scene asks for a reset (`bSucceedHealthAndMantra=0`), but `BCSeqAct_ChangePDEModePlayable` applies it only along with a new pawn class. "Burst gauge at start" (`burststart`) near 100 makes it happen; so did `ASURA_AUTOPILOT`.

Fix (uescript.cpp, `gauge_fight_note` / `gauge_fight_start`): when one of these fights starts, a full gauge is put one point below full, and the next hit sends the event. By playable parameter: episode 4 (BC-S030_L02), episode 9 (BC-S080_L05), episode 16 (BC-S180_L06 and L07), found by reading the gauge events in the main and play packages. Only episode 16 L07 was seen failing and tested. Before: no BURST prompt in over 3 minutes at 30 and 60 fps (logs\ep16c*_95). After: BURST after 50-75 s (logs\ep16d30_play, ep16e*). Retrying from the checkpoint is not tested.

Without `--log`, `[spike]` lines are now only for frames over 1.5 target frames (at least 30 ms), 2,000 at most, and the version is printed: RecompLauncher keeps stderr and sends its last 2 MB, which ordinary 20.8 ms frames on a 144 Hz display used to fill. To check that output, start the exe from a program without a console (pyw): from a terminal it prints into the terminal.

### Lost graphics device, and shader preparation on small CPUs (2026-12-27, player report "black screen", Intel HD 4600)

The device was removed (887A0005) at frame 153, the first real 3D scene, and nothing looked at it: the game ran on behind a black screen. Now `check_device` (xenos.cpp) runs after every Present: a lost device ends the game with a message naming the reason (GetDeviceRemovedReason), what to try, the GPU, its driver and the resolution, saved as logs\gpu_<date>. Under RecompLauncher there is no message box: exit code 7, whose text is in recomplauncher.json. The log also states driver, resolution, MSAA, fps and display at the start (`[gfx] driver`). Test: `ASURA_TESTDEVICELOST=<frame>` (simulated only; a real loss was not provoked). Why the HD 4600 failed is unknown: this PC's newer Intel graphics showed the title fine at 1x and 2x (`ASURA_ADAPTER=1`, logs\hd_in1, hd_in2).

Shader preparation on 4 threads took that player 55 minutes: 1 worker (threads / 3), and extra threads only came above 7. Now it uses all the CPU's threads but one. Tested pinned to 4 threads (`ASURA_CORES=4`): 432 shaders in 75 s with 3 threads, 171 with 1. `ASURA_SHADERCACHE=<dir>` gives an empty cache for such a test.
