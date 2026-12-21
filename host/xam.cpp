// xam: input, the local profile, content (saves and DLC), enumerators, notifications, system UI, messages, loader, tasks, net stubs.
// Saves live in <root>\saves\<file name> with a <file name>.xcontent beside each (the XCONTENT_DATA the game created it with).
// DLC is game\dlc\<package> (read only), named by game\dlc\<package>.name.
#include "kernel.h"
#include "achievements.h"
#include <windows.h>
#include <xinput.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <random>
#include <cmath>
#include <thread>
#include <unordered_map>
#include <vector>
#pragma comment(lib, "xinput.lib")

static constexpr uint32_t kTitleId = 0x43430817;
static constexpr uint64_t kXuid = 0xE000000000000001ull;
static constexpr uint32_t kDevice = 1;                 // the one storage device: "Hard Drive"
static constexpr uint32_t kContentDataSize = 0x134;    // XCONTENT_DATA {u32 device; u32 type; wchar name[128]; char file[42]; pad}

void complete_overlapped(uint32_t ov, uint32_t status, uint32_t length) {
    // XOVERLAPPED: +0 InternalLow (result), +4 InternalHigh (length), +8 InternalContext, +0xC event, +0x10 completion routine, +0x18 extended error
    wr32(ov + 0x04, length);
    wr32(ov + 0x18, status);
    wr32(ov + 0x00, status);
    if (uint32_t ev = rd32(ov + 0x0C)) event_set_by_handle(ev);
    if (uint32_t r = rd32(ov + 0x10)) LOG("[xam] overlapped %08X completion routine %08X not called\n", ov, r);
}
static uint32_t finish(uint32_t ov, uint32_t status, uint32_t length = 0) {
    if (ov) { complete_overlapped(ov, status, length); return ERROR_IO_PENDING; }
    return status;
}

// ======================================================================== input
static std::atomic<int> g_pad{-1};
static bool pad_read(XINPUT_STATE& s) {
    int p = g_pad.load();
    if (p >= 0) { if (XInputGetState((DWORD)p, &s) == ERROR_SUCCESS) return true; g_pad = -1; LOG("[input] controller %d disconnected\n", p); }
    static std::atomic<ULONGLONG> nextScan{0};
    ULONGLONG now = GetTickCount64();
    if (now < nextScan.load()) return false;
    nextScan = now + 2000;
    for (DWORD i = 0; i < XUSER_MAX_COUNT; i++) if (XInputGetState(i, &s) == ERROR_SUCCESS) { g_pad = (int)i; LOG("[input] controller %lu is user 0\n", i); return true; }
    return false;
}
// ASURA_AUTOINPUT="<once>|<loop>": one step per ASURA_AUTOINPUTMS (500) from 10 s after the first poll.
// S Start, B Back, A, b (B button), X, Y, U/D/L/R d-pad, u/d/l/r left stick, T/Z triggers, W both triggers, K both sticks down, C left stick circling counterclockwise, '.' nothing.
static bool auto_input(uint32_t st) {
    static const char* env = getenv("ASURA_AUTOINPUT");
    if (!env) return false;
    static const std::string pat = env;
    static const size_t bar = pat.find('|');
    static const std::string once = bar == std::string::npos ? pat : pat.substr(0, bar), loop = bar == std::string::npos ? "" : pat.substr(bar + 1);
    static const ULONGLONG t0 = GetTickCount64();
    static const uint32_t step = getenv("ASURA_AUTOINPUTMS") ? (uint32_t)atoi(getenv("ASURA_AUTOINPUTMS")) : 500;
    ULONGLONG el = GetTickCount64() - t0;
    uint16_t b = 0; int16_t lx = 0, ly = 0, ry = 0; uint8_t lt = 0, rt = 0; uint32_t cyc = 0;
    if (el >= 10000) {
        cyc = (uint32_t)((el - 10000) / step);
        char c = cyc < once.size() ? once[cyc] : (loop.empty() ? '.' : loop[(cyc - once.size()) % loop.size()]);
        switch (c) {
          case 'S': b = 0x0010; break; case 'B': b = 0x0020; break; case 'A': b = 0x1000; break; case 'b': b = 0x2000; break;
          case 'X': b = 0x4000; break; case 'Y': b = 0x8000; break; case 'U': b = 0x0001; break; case 'D': b = 0x0002; break;
          case 'L': b = 0x0004; break; case 'R': b = 0x0008; break; case 'u': ly = 32000; break; case 'd': ly = -32000; break;
          case 'l': lx = -32000; break; case 'r': lx = 32000; break; case 'T': rt = 255; break; case 'Z': lt = 255; break;
          case 'W': lt = rt = 255; break;                     // both triggers (the first episode 1 prompt)
          case 'K': ly = ry = -32000; break;                  // both sticks pushed down (the LS/RS prompt)
          case 'C': {                                         // left stick turning counterclockwise, two turns per step
              const double a = 6.283185307 * 2.0 * (double)((el - 10000) % step) / step;
              lx = (int16_t)(30000 * cos(a)); ly = (int16_t)(30000 * sin(a)); break; }
        }
    }
    wr32(st, cyc + 1); wr16(st + 4, b); g_base[st + 6] = lt; g_base[st + 7] = rt; wr16(st + 8, (uint16_t)lx); wr16(st + 10, (uint16_t)ly);
    wr16(st + 14, (uint16_t)ry);
    return true;
}
// ASURA_INPUTREC=<file>: write every change of the pad state as "ms buttons lt rt lx ly rx ry" (ms since the first poll).
// ASURA_INPUTPLAY=<file>: play such a file back instead of the pad (the state of the last line whose time has passed).
// Timing is wall-clock, so a playback drifts with loading times; start both runs the same way (ASURA_SKIPINTRO and the same save).
struct PadRec { uint32_t ms; uint16_t b; uint8_t lt, rt; int16_t lx, ly, rx, ry; };
static ULONGLONG input_t0() { static const ULONGLONG t0 = GetTickCount64(); return t0; }
// Time the game spent stalled by debug captures (F9 saving images): playback leaves it out, so a capture does not make it run ahead of the game.
static std::atomic<uint64_t> g_inputPauseMs{0};
void input_clock_pause(uint64_t ms) { g_inputPauseMs += ms; }
static bool input_play(uint32_t st) {
    static const char* path = getenv("ASURA_INPUTPLAY");
    if (!path) return false;
    static std::vector<PadRec> recs = [] {
        std::vector<PadRec> v;
        if (FILE* f = fopen(path, "r")) {
            PadRec r{}; unsigned b, lt, rt; int lx, ly, rx, ry;
            while (fscanf(f, "%u %x %u %u %d %d %d %d", &r.ms, &b, &lt, &rt, &lx, &ly, &rx, &ry) == 8) {
                r.b = (uint16_t)b; r.lt = (uint8_t)lt; r.rt = (uint8_t)rt; r.lx = (int16_t)lx; r.ly = (int16_t)ly; r.rx = (int16_t)rx; r.ry = (int16_t)ry; v.push_back(r);
            }
            fclose(f);
        }
        LOG("[input] playing %zu recorded states from %s\n", v.size(), path);
        return v;
    }();
    static size_t i = 0;
    const uint32_t now = (uint32_t)(GetTickCount64() - input_t0() - g_inputPauseMs.load());
    while (i + 1 < recs.size() && recs[i + 1].ms <= now) i++;
    {   // ASURA_INPUTCAPTURE=ms,ms,...: an F9 capture when the replay clock passes each time (the capture also holds the 3.5 s before it)
        static std::vector<uint32_t> at = [] {
            std::vector<uint32_t> v;
            if (const char* e = getenv("ASURA_INPUTCAPTURE")) for (const char* p = e; *p;) { char* x; const unsigned long t = strtoul(p, &x, 10); if (x == p) break; v.push_back((uint32_t)t); p = (*x == ',') ? x + 1 : x; }
            return v;
        }();
        static size_t next = 0;
        void capture_request();
        while (next < at.size() && now >= at[next]) { capture_request(); next++; }
    }
    static const uint32_t kUntil = getenv("ASURA_INPUTPLAYUNTIL") ? (uint32_t)strtoul(getenv("ASURA_INPUTPLAYUNTIL"), nullptr, 10) : 0;   // stop the replay here (ms)
    if (kUntil && now >= kUntil) {
        static bool said = false;
        if (!said) { said = true; LOG("[input] replay stopped at %u ms (ASURA_INPUTPLAYUNTIL); the pad is live again\n", kUntil); }
        return false;
    }
    if (!recs.empty() && i + 1 == recs.size() && now > recs[i].ms + 2000) {   // the recording is over: hand the pad back
        static bool said = false;
        if (!said) { said = true; LOG("[input] recording played to the end; the pad is live again\n"); }
        return false;
    }
    static uint32_t packet = 0;
    if (!recs.empty() && recs[i].ms <= now) {
        const PadRec& r = recs[i];
        wr16(st + 4, r.b); g_base[st + 6] = r.lt; g_base[st + 7] = r.rt;
        wr16(st + 8, (uint16_t)r.lx); wr16(st + 10, (uint16_t)r.ly); wr16(st + 12, (uint16_t)r.rx); wr16(st + 14, (uint16_t)r.ry);
        packet = (uint32_t)i + 1;
    }
    wr32(st, packet);
    return true;
}
static void input_record(const XINPUT_GAMEPAD& g) {
    static const char* path = getenv("ASURA_INPUTREC");
    if (!path) return;
    static FILE* f = fopen(path, "w");
    static XINPUT_GAMEPAD last{}; static bool any = false;
    if (!f || (any && !memcmp(&last, &g, sizeof g))) return;
    last = g; any = true;
    fprintf(f, "%u %04X %u %u %d %d %d %d\n", (unsigned)(GetTickCount64() - input_t0()), g.wButtons, g.bLeftTrigger, g.bRightTrigger, g.sThumbLX, g.sThumbLY, g.sThumbRX, g.sThumbRY);
    fflush(f);
}
// ASURA_AUTOQTE=1: while the renderer sees a QTE prompt (xenos.cpp, qte_active), add its answer to the pad state, whatever the input
// source. Buttons are tapped at about 10 presses a second, which both answers a single press and mashes; triggers and stick pushes are held.
uint32_t qte_active();   // xenos.cpp
// The answer to put on the pad: buttons tapped, triggers held, a stick direction held (0 left, 1 down, 2 right, 3 up) or circled.
struct QteAnswer { uint16_t buttons = 0; bool lt = false, rt = false, lRot = false, rRot = false; int lDir = -1, rDir = -1; int rot = 0; /* 1 clockwise, 2 counterclockwise, 0 default */ bool any() const { return buttons || lt || rt || lRot || rRot || lDir >= 0 || rDir >= 0; } };
// From the game's QTE judge (hooks.cpp): its active prompts and their input codes. The codes are the game's EBCGameButtonCommand
// (dumped with ASURA_ENUMDUMP, 2026-11-21): 1 A, 2 X, 3 Y, 4 B, 5 Start, 6 Back, 7 LT, 8 RT, 9 LB, 10 RB, 11-14 d-pad up/left/down/right,
// 15/16 LS/RS click, 17-20 left stick up/down/left/right, 21-24 right stick up/down/left/right, 25-29 Random_ABXY / LRButton /
// LRTrigger / LSRS / All, 30 Assult (B), 31 HeavyAssult (Y), 32 Jump (A), 33 Shot (X), 34 FinishAttack, 35 Burst (RT), 36/37 the
// stick clockwise / counterclockwise, 38/39 LS, 40/41 RS clockwise / counterclockwise, 42 RightDown. The stick codes were read as
// left/down/right/up before, so a "both sticks left" QTE got both sticks pushed right (episode 16's softlock). Returns false for a
// code with no fixed button (the Random ones, FinishAttack), so the icon detection answers instead.
uint32_t qte_judge();   // hooks.cpp
static bool qte_from_judge(QteAnswer& a) {
    const uint32_t j = qte_judge();
    if (!j) return true;
    const uint32_t data = rd32(j + 0x1C4), n = rd32(j + 0x1C8);
    bool known = true;
    for (uint32_t i = 0; i < n && i < 8 && data; i++) {
        const uint32_t e = data + i * 92, cp = rd32(e), cn = rd32(e + 4), kind = g_base[e + 12], pos = rd32(e + 52);
        if (!cp || cn == 0 || cn > 8) continue;
        const uint32_t from = kind == 0 ? pos : 0, to = kind == 0 ? pos + 1 : (kind == 1 ? 1 : cn);
        for (uint32_t k = from; k < to && k < cn; k++) {
            const uint8_t c = g_base[cp + k];
            static const uint16_t kFace[5] = { 0, 0x1000, 0x4000, 0x8000, 0x2000 };   // A X Y B
            static const int kDir[4] = { 3, 1, 0, 2 };                      // up, down, left, right -> this file's 0 left 1 down 2 right 3 up
            if (c >= 1 && c <= 4) a.buttons |= kFace[c];
            else if (c == 5) a.buttons |= 0x0010;
            else if (c == 6) a.buttons |= 0x0020;
            else if (c == 7) a.lt = true;
            else if (c == 8 || c == 35) a.rt = true;
            else if (c == 9) a.buttons |= 0x0100;
            else if (c == 10) a.buttons |= 0x0200;
            else if (c == 11) a.buttons |= 0x0001;
            else if (c == 12) a.buttons |= 0x0004;
            else if (c == 13) a.buttons |= 0x0002;
            else if (c == 14) a.buttons |= 0x0008;
            else if (c == 15) a.buttons |= 0x0040;
            else if (c == 16) a.buttons |= 0x0080;
            else if (c >= 17 && c <= 20) a.lDir = kDir[c - 17];
            else if (c >= 21 && c <= 24) a.rDir = kDir[c - 21];
            else if (c == 30) a.buttons |= 0x2000;
            else if (c == 31) a.buttons |= 0x8000;
            else if (c == 32) a.buttons |= 0x1000;
            else if (c == 33) a.buttons |= 0x4000;
            else if (c >= 36 && c <= 39) { a.lRot = true; a.rot = (c % 2 == 0) ? 1 : 2; }
            else if (c == 40 || c == 41) { a.rRot = true; a.rot = c == 40 ? 1 : 2; }
            else { static uint32_t warned[8] = {}; if (!(warned[c >> 5] & (1u << (c & 31)))) { warned[c >> 5] |= 1u << (c & 31); LOG("[qte] judge asks for unknown input code %u (kind %u): answering from the prompt icons\n", c, kind); } known = false; }
        }
    }
    return known;
}
static void qte_from_icons(QteAnswer& a) {                                  // the renderer's prompt detection (xenos.cpp kQteTex)
    const uint32_t m = qte_active();
    if (m & 1) a.buttons |= 0x1000;
    if (m & 2) a.buttons |= 0x2000;
    if (m & 4) a.buttons |= 0x4000;
    // Y: the combat prompts' Y icon (the user's episode 16 run: never answered, the icon was not in xenos.cpp's table). The timed
    // (Synchronic) tracks show the same icon, and a Y tapped from the start of their window would be early: those are left to
    // their timed press (hooks.cpp synchronic_auto) while a track was polled in the last 0.3 s. ASURA_AUTOQTE only: with
    // ASURA_BURSTAUTO every icon on screen was a BURST prompt, and Y never is.
    bool synchronic_hiding();
    static const bool kAutoQte = [] { const char* e = getenv("ASURA_AUTOQTE"); return e && *e && strcmp(e, "0") != 0; }();
    if ((m & 8) && kAutoQte && !synchronic_hiding()) a.buttons |= 0x8000;
    if (m & 16) a.lt = true;
    if (m & 32) a.rt = true;
    if (m & 256) { if ((m & 64) || !(m & 128)) a.lRot = true; if (m & 128) a.rRot = true; }
    else { if (m & 64) a.lDir = 1; if (m & 128) a.rDir = 1; }
}
// ASURA_AUTOQTE=1: answer QTEs from the judge (icons where it asks for something unknown); ASURA_AUTOQTE=icons: from the icons only.
// Buttons are tapped at about 10 presses a second (answers presses and mashing); triggers and stick directions are held.
// ASURA_BURSTAUTO=1: with ASURA_QTESKIP (uescript.cpp), which passes the QTEs without showing them, any prompt the renderer still sees
// is a gameplay one, the BURST prompt (RT at a full gauge): answered from its icon, which the renderer also hides. Off by default.
static void qte_apply(uint32_t st) {
    static const char* kMode = [] { const char* e = getenv("ASURA_AUTOQTE"); return (e && *e && strcmp(e, "0") != 0) ? e : (const char*)nullptr; }();   // "0" means off
    static const bool kSkip = [] { const char* e = getenv("ASURA_BURSTAUTO"); return e && *e && strcmp(e, "0") != 0; }();
    bool story_qteskip(); bool story_mash_active(); bool story_mash_recent();
    // Story Mode: a tug-of-war prompt (uescript.cpp). Its meter is filled directly there, with no presses (each press played its
    // sound); ASURA_MASHPRESS=1 presses its buttons here instead, as first done.
    static const bool kMashPress = [] { const char* e = getenv("ASURA_MASHPRESS"); return e && *e && strcmp(e, "0") != 0; }();
    const bool mash = story_qteskip() && story_mash_active() && (kMashPress || kMode);
    // Story Mode: the combat prompts (a gold medallion over an enemy, Y or B at random) are not QTE actions, so the skip never saw them
    // (episode 22's boss, the user's run logs\rec_20261122_121049 f=14655). Pressed from their icons: the combat Y (QTE_YC, not the
    // QTE/Synchronic Y icon, which episode 22 draws all the time) and B; not while a QTE Story Mode leaves to the player is up
    // ("Shut Wyzen Up" and the like, uescript.cpp story_manual_recent) or a Synchronic track plays.
    if (!kMode && !kSkip && !mash && story_qteskip()) {
        bool story_manual_recent(); bool synchronic_hiding();
        const uint32_t m = qte_active();
        // nor during a tug of war, which Story Mode fills without presses (each press plays its sound: the B pressed at episode 22's
        // f=20711, logs\rec_20261122_122628, was heard)
        if (!(m & (512 | 2)) || story_manual_recent() || synchronic_hiding() || story_mash_active() || story_mash_recent()) return;
        QteAnswer s;
        if (m & 512) s.buttons |= 0x8000;
        if (m & 2) s.buttons |= 0x2000;
        if ((GetTickCount64() / 50) % 2 == 0) wr16(st + 4, rd16(st + 4) | s.buttons);
        static uint32_t packet = 0x50000000;
        wr32(st, ++packet);
        static uint16_t lastB = 0;
        if (s.buttons != lastB) { LOG("[story] combat prompt: pressing %s%s\n", (s.buttons & 0x8000) ? "Y" : "", (s.buttons & 0x2000) ? "B" : ""); lastB = s.buttons; }
        return;
    }
    if (!kMode && !kSkip && !mash) return;
    if (!kMode && !mash && story_qteskip() && story_mash_active()) return;  // ASURA_BURSTAUTO during a tug of war: nothing pressed either
    static const bool kIconsOnly = kMode ? !strcmp(kMode, "icons") : false;
    QteAnswer a;
    if (kIconsOnly || !qte_from_judge(a) || !a.any()) { a = QteAnswer(); qte_from_icons(a); }   // the judge has nothing for BURST: its icon
    // Story Mode's tug of war (mash only, no ASURA_AUTOQTE / ASURA_BURSTAUTO): the meter ends in an RT BURST, left to the player like
    // every BURST (the user's call); the renderer shows its prompt again once the RT icon is drawn (xenos.cpp).
    if (mash && !kMode && !kSkip) a.rt = false;
    if (!a.any()) return;
    const bool tapDown = (GetTickCount64() / 50) % 2 == 0;                 // 50 ms down, 50 ms up
    if (tapDown) wr16(st + 4, rd16(st + 4) | a.buttons);
    // Triggers are held, as a QTE asks; with ASURA_AUTOPILOT they are tapped (150 ms down, 150 up): its own RT presses could have RT down
    // already when a BURST prompt appears, and a trigger held from before never gives the game a new press (episode 8's chase never ended).
    static const bool kAutoTap = [] { const char* e = getenv("ASURA_AUTOPILOT"); return e && *e && strcmp(e, "0") != 0; }();
    const bool trigDown = !kAutoTap || (GetTickCount64() / 150) % 2 == 0;
    if (a.lt) g_base[st + 6] = trigDown ? 255 : 0;
    if (a.rt) g_base[st + 7] = trigDown ? 255 : 0;
    static const int16_t dx[4] = { -32767, 0, 32767, 0 }, dy[4] = { 0, -32767, 0, 32767 };
    // About 2 turns a second. Counterclockwise for a QTE (episode 1's code 37 prompt); clockwise for a tug of war: the user won both
    // rotate tug of wars turning clockwise (episode 5, episode 11: replays rec_20261113_230159, rec_20261115_163928), and turning
    // counterclockwise never filled episode 11's meter, a softlock (logs\rec_20261115_162855_2.mp4 3:41). ASURA_MASHROT=cw / ccw forces one way.
    static const int kRot = [] { const char* e = getenv("ASURA_MASHROT"); return !e ? 0 : !_stricmp(e, "cw") ? 1 : !_stricmp(e, "ccw") ? 2 : 0; }();
    const bool cw = kRot ? kRot == 1 : a.rot ? a.rot == 1 : mash;
    double ang = (double)(GetTickCount64() % 500) / 500.0 * 6.283185307;
    if (cw) ang = -ang;
    const int16_t cx = (int16_t)(cos(ang) * 32000.0), cy = (int16_t)(sin(ang) * 32000.0);
    if (a.lRot) { wr16(st + 8, (uint16_t)cx); wr16(st + 10, (uint16_t)cy); }
    else if (a.lDir >= 0) { wr16(st + 8, (uint16_t)dx[a.lDir]); wr16(st + 10, (uint16_t)dy[a.lDir]); }
    if (a.rRot) { wr16(st + 12, (uint16_t)cx); wr16(st + 14, (uint16_t)cy); }
    else if (a.rDir >= 0) { wr16(st + 12, (uint16_t)dx[a.rDir]); wr16(st + 14, (uint16_t)dy[a.rDir]); }
    static uint32_t packet = 0x40000000;
    wr32(st, ++packet);                                                     // a new packet number, so the game reads it as changed
    static uint64_t lastSig = 0;
    const uint64_t sig = a.buttons | (uint64_t)a.lt << 16 | (uint64_t)a.rt << 17 | (uint64_t)a.lRot << 18 | (uint64_t)a.rRot << 19 | (uint64_t)(a.lDir + 1) << 20 | (uint64_t)(a.rDir + 1) << 24;
    if (sig != lastSig) { LOG("[qte] answering%s: buttons %04X%s%s%s%s%s left stick %d right stick %d\n", mash ? " (tug of war)" : "", a.buttons, a.lt ? " LT" : "", a.rt ? " RT" : "", a.lRot ? " rotate-L" : "", a.rRot ? " rotate-R" : "", (a.lRot || a.rRot) ? (cw ? " clockwise" : " counterclockwise") : "", a.lDir, a.rDir); lastSig = sig; }
}
// What the game was last given (buttons, LT << 16, RT << 24), and the input clock (ms since the first poll, as ASURA_INPUTREC writes it):
// for logs that line game events up with the pad (ASURA_SYNCLOG, hooks.cpp).
static std::atomic<uint32_t> g_lastPad{0};
static std::atomic<ULONGLONG> g_pressFrom{0}, g_pressUntil{0};
static std::atomic<uint16_t> g_pressButtons{0};
void input_press_at(uint16_t buttons, uint32_t delayMs, uint32_t holdMs) {   // hold these buttons for holdMs, starting delayMs from now
    const ULONGLONG now = GetTickCount64();
    g_pressButtons = buttons; g_pressFrom = now + delayMs; g_pressUntil = now + delayMs + holdMs;
}
uint32_t input_last_pad() { return g_lastPad.load(); }
uint32_t input_clock_ms() { return (uint32_t)(GetTickCount64() - input_t0()); }
// XamInputGetState(user, flags, XINPUT_STATE*): {u32 packet; u16 buttons; u8 lt, rt; s16 lx, ly, rx, ry}
static void XamInputGetState_(PPCContext& ctx, uint8_t*) {
    uint32_t user = ctx.r3.u32, st = ctx.r5.u32;
    if (user != 0 && user != 0xFF) { ctx.r3.u64 = ERROR_DEVICE_NOT_CONNECTED; return; }
    if (!st) { ctx.r3.u64 = 0; return; }
    memset(g_base + st, 0, 16);
    input_t0();
    {   // the Graphics Options menu (options.cpp) has the pad: the game sees nothing pressed
        bool options_capturing();
        if (options_capturing()) { static uint32_t packet = 0x20000000; wr32(st, ++packet); ctx.r3.u64 = 0; return; }
    }
    // ASURA_AUTOPILOT=1 (testing): once the input replay is over (or stopped by ASURA_INPUTPLAYUNTIL), the game gets the left stick held forward
    // instead of the pad, so melee stretches move on by themselves; with ASURA_QTESKIP, ASURA_BURSTAUTO and the full Burst gauge (uescript.cpp,
    // story_autopilot) fights end in a BURST, the same way every run, so a test can reach scenes a replay falls out of step before.
    static const bool kAutopilot = [] { const char* e = getenv("ASURA_AUTOPILOT"); return e && *e && strcmp(e, "0") != 0; }();
    bool played = input_play(st);
    if (!played && kAutopilot && getenv("ASURA_INPUTPLAY")) {
        static uint32_t packet = 0x30000000;
        static bool said = false;
        if (!said) { said = true; LOG("[autopilot] the replay is over: holding the left stick forward from here\n"); }
        // and fights: B (weak attack) tapped about 7 times a second, Y (strong attack, when available) every ~1.2 s, LT (power move) every ~3 s
        const ULONGLONG t = GetTickCount64();
        uint16_t b = ((t / 70) & 1) ? 0x2000 : 0;                           // B
        if ((t % 1200) < 100) b |= 0x8000;                                  // Y
        if ((t % 3000) < 1500) b |= 0x4000;                                 // X held: rapid fire in the shooting stretches
        // LB held (lock-on): the forward stick then walks toward the locked enemy. Without it the autopilot could stand attacking a wall
        // while the enemies hit it from a distance (the user, episode 9). Let go for 0.2 s every 2 s, so a new target is taken once one
        // dies. ASURA_AUTOPILOTNOLB=1: no lock-on.
        static const bool kNoLb = getenv("ASURA_AUTOPILOTNOLB") != nullptr;
        if (!kNoLb && (t % 2000) >= 200) b |= 0x0100;                       // LB
        // ASURA_AUTOSKIP=<frame>: also tap Back (skips cinematics without QTEs) about once a second until that game frame, so the scene to
        // look at plays normally. While the next part still loads the game shows a "no fast forward" sign and ignores it; a later tap gets in.
        static const uint64_t kSkipUntil = getenv("ASURA_AUTOSKIP") ? _strtoui64(getenv("ASURA_AUTOSKIP"), nullptr, 10) : 0;
        uint64_t gpu_frame_number();
        if (kSkipUntil && gpu_frame_number() < kSkipUntil && (t % 1000) < 100) b |= 0x0020;   // Back
        wr32(st, ++packet); wr16(st + 4, b); wr16(st + 10, (uint16_t)32767);
        if ((t % 3000) < 150) g_base[st + 6] = 255;                         // LT
        if ((t % 2000) >= 1000 && (t % 2000) < 1300) g_base[st + 7] = 255;  // RT: BURST whenever the game allows it (the gauge is kept full)
        played = true;
    }
    if (!played && !auto_input(st)) {
        XINPUT_STATE xs;
        if (pad_read(xs)) {
            const XINPUT_GAMEPAD& g = xs.Gamepad;
            input_record(g);
            wr32(st, xs.dwPacketNumber); wr16(st + 4, g.wButtons); g_base[st + 6] = g.bLeftTrigger; g_base[st + 7] = g.bRightTrigger;
            wr16(st + 8, (uint16_t)g.sThumbLX); wr16(st + 10, (uint16_t)g.sThumbLY); wr16(st + 12, (uint16_t)g.sThumbRX); wr16(st + 14, (uint16_t)g.sThumbRY);
        }
    }
    qte_apply(st);
    {   // a timed press asked for by the host (hooks.cpp, Synchronic QTEs in Story Mode): buttons held from `from` to `until` (GetTickCount64 ms)
        const ULONGLONG now = GetTickCount64();
        if (now >= g_pressFrom.load() && now < g_pressUntil.load()) wr16(st + 4, rd16(st + 4) | g_pressButtons.load());
    }
    {   // QUIT GAME, a fifth row on the main menu (xenos.cpp quitmenu_*): Down on EXTRAS selects it. While it is selected the game sees nothing;
        // Up goes back to EXTRAS (the game's cursor never left it), Down hands over to the game (which wraps to NEW GAME), B goes to the game
        // (back to the title), A closes the game. A Down or Up the host acted on is kept from the game until it is let go (no repeats).
        // It is also reached by Up from NEW GAME (the game's cursor then stays on NEW GAME, so from QUIT GAME Down goes back there and Up
        // hands over to the game, which wraps to EXTRAS). `from` is the row the game's cursor stayed on.
        int quitmenu_row(); bool quitmenu_active(); void quitmenu_set(bool); void quitmenu_quit();
        static int prevDir = 0, from = 3; static bool prevA = false, prevB = false, swallow = false;
        const uint16_t btn = rd16(st + 4);
        const int16_t lx = (int16_t)rd16(st + 8), ly = (int16_t)rd16(st + 10);
        const int dir = ((btn & 0x0002) || ly < -16000) ? 1 : ((btn & 0x0001) || ly > 16000) ? -1 : 0;   // 1 down, -1 up
        const bool a = (btn & 0x1000) != 0, bb = (btn & 0x2000) != 0;
        const bool dirEdge = dir != 0 && dir != prevDir, aEdge = a && !prevA, bEdge = bb && !prevB;
        prevDir = dir; prevA = a; prevB = bb;
        const int row = quitmenu_row();
        bool neutral = false;
        if (row < 0) { if (quitmenu_active()) quitmenu_set(false); swallow = false; }
        else if (!quitmenu_active()) {
            if (row == 3 && dirEdge && dir == 1) { quitmenu_set(true); swallow = true; from = 3; }
            else if (row == 0 && dirEdge && dir == -1) { quitmenu_set(true); swallow = true; from = 0; }
        } else {
            neutral = true;
            const int back = from == 3 ? -1 : 1;                                // the way back to the row the game's cursor stayed on
            if (dirEdge && dir == back) { quitmenu_set(false); swallow = true; }
            else if (dirEdge && dir == -back) { quitmenu_set(false); neutral = false; swallow = false; }   // the game moves on, wrapping past its ends
            else if (bEdge) { quitmenu_set(false); neutral = false; }
            else if (aEdge) quitmenu_quit();
        }
        if (swallow) {
            if (dir == 0) swallow = false;
            else { wr16(st + 4, rd16(st + 4) & ~0x000Fu); wr16(st + 8, 0); wr16(st + 10, 0); }   // d-pad and left stick held back
        }
        if (neutral) { wr16(st + 4, 0); g_base[st + 6] = 0; g_base[st + 7] = 0; for (int k = 8; k < 16; k += 2) wr16(st + k, 0); }
        (void)lx;
    }
    g_lastPad =(uint32_t)rd16(st + 4) | (uint32_t)g_base[st + 6] << 16 | (uint32_t)g_base[st + 7] << 24;
    ctx.r3.u64 = 0;
}
static void XamInputSetState_(PPCContext& ctx, uint8_t*) {
    int p = g_pad.load();
    if (p >= 0 && ctx.r5.u32) { XINPUT_VIBRATION v{ rd16(ctx.r5.u32), rd16(ctx.r5.u32 + 2) }; XInputSetState((DWORD)p, &v); }
    ctx.r3.u64 = (ctx.r3.u32 == 0 || ctx.r3.u32 == 0xFF) ? 0 : ERROR_DEVICE_NOT_CONNECTED;
}
static void XamInputGetCapabilities_(PPCContext& ctx, uint8_t*) {
    uint32_t user = ctx.r3.u32, caps = ctx.r5.u32;
    if (user != 0 && user != 0xFF) { ctx.r3.u64 = ERROR_DEVICE_NOT_CONNECTED; return; }
    if (caps) { memset(g_base + caps, 0, 20); g_base[caps] = 1; g_base[caps + 1] = 1; wr16(caps + 2, 0); wr16(caps + 4, 0xF3FF); g_base[caps + 6] = 0xFF; g_base[caps + 7] = 0xFF; }
    ctx.r3.u64 = 0;
}

// ======================================================================== profile
static void XamUserGetSigninState_(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = (ctx.r3.u32 == 0) ? 1 : 0; }   // signed in locally
static void XamUserGetXUID_(PPCContext& ctx, uint8_t*) {
    if (ctx.r3.u32 != 0) { ctx.r3.u64 = 0x534; return; }   // ERROR_NO_SUCH_USER
    if (ctx.r5.u32) wr64(ctx.r5.u32, kXuid);
    ctx.r3.u64 = 0;
}
static void XamUserGetName_(PPCContext& ctx, uint8_t*) {
    if (ctx.r3.u32 != 0) { ctx.r3.u64 = 0x534; return; }
    const char* n = "Player";
    if (ctx.r4.u32 && ctx.r5.u32) { uint32_t k = std::min<uint32_t>((uint32_t)strlen(n), ctx.r5.u32 - 1); memcpy(g_base + ctx.r4.u32, n, k); g_base[ctx.r4.u32 + k] = 0; }
    ctx.r3.u64 = 0;
}
// XamUserGetSigninInfo(user, flags, info*): {u64 xuid; u32 unk; u32 state; u32 unk; u32 unk; char name[16]}
static void XamUserGetSigninInfo_(PPCContext& ctx, uint8_t*) {
    uint32_t p = ctx.r5.u32;
    if (!p) { ctx.r3.u64 = 87; return; }
    memset(g_base + p, 0, 0x28);
    if (ctx.r3.u32 == 0) { wr64(p, kXuid); wr32(p + 0xC, 1); strcpy((char*)gp(p + 0x18), "Player"); ctx.r3.u64 = 0; }
    else ctx.r3.u64 = 0x534;
}
static void XamUserCheckPrivilege_(PPCContext& ctx, uint8_t*) { if (ctx.r5.u32) wr32(ctx.r5.u32, 1); ctx.r3.u64 = 0; }
static void XamUserAreUsersFriends_(PPCContext& ctx, uint8_t*) { if (ctx.r6.u32) wr32(ctx.r6.u32, 0); ctx.r3.u64 = finish(ctx.r7.u32, 0); }
static void XamUserGetMembershipTierFromXUID_(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = 6; }   // gold
static void XamUserGetOnlineCountryFromXUID_(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = 103; }  // US
// XamUserReadProfileSettings(title, user, xuid_count, xuids*, setting_count, setting_ids*, buffer_size*, buffer*, overlapped*)
// Answers every setting as "not set" so the game uses its defaults. Result: {u32 count; u32 settings*} then 0x28-byte entries
// {u32 source; u32 pad; u32 user; u32 pad; u32 id; u32 pad; X_USER_DATA {u8 type; pad[7]; u64 value}}.
static void XamUserReadProfileSettings_(PPCContext& ctx, uint8_t*) {
    uint32_t count = ctx.r7.u32, ids = ctx.r8.u32, sizeP = ctx.r9.u32, buf = ctx.r10.u32;
    uint32_t ov = rd32(ctx.r1.u32 + 0x54);
    uint32_t xuids = ctx.r5.u32 ? ctx.r5.u32 : 1;
    uint32_t need = 8 + count * xuids * 0x28;
    if (!buf || rd32(sizeP) < need) { wr32(sizeP, need); ctx.r3.u64 = 122; return; }   // ERROR_INSUFFICIENT_BUFFER
    memset(g_base + buf, 0, need);
    wr32(buf, count * xuids); wr32(buf + 4, buf + 8);
    for (uint32_t u = 0; u < xuids; u++) for (uint32_t i = 0; i < count; i++) {
        uint32_t e = buf + 8 + (u * count + i) * 0x28, id = rd32(ids + i * 4);
        wr32(e, 0); wr32(e + 8, ctx.r4.u32); wr32(e + 0x10, id); g_base[e + 0x18] = (uint8_t)(id >> 28);
    }
    LOG("[xam] XamUserReadProfileSettings %u settings -> defaults\n", count);
    ctx.r3.u64 = finish(ov, 0);
}
static void XamUserWriteProfileSettings_(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = finish(ctx.r8.u32, 0); }

// ======================================================================== enumerators
struct Enumerator { std::vector<std::vector<uint8_t>> items; size_t next = 0; uint32_t itemSize = 0; uint32_t priv = 0; };
static std::mutex g_enLock;
static std::unordered_map<uint32_t, Enumerator> g_enums;
static uint32_t enum_create(Enumerator e) {
    uint32_t h = handle_create(ob_create(0, 1, 0x10));
    std::lock_guard<std::mutex> g(g_enLock); g_enums[h] = std::move(e);
    return h;
}
// XamEnumerate(handle, flags, buffer, size, items_returned*, overlapped*)
static void XamEnumerate_(PPCContext& ctx, uint8_t*) {
    uint32_t h = ctx.r3.u32, buf = ctx.r5.u32, size = ctx.r6.u32, out = ctx.r7.u32, ov = ctx.r8.u32, n = 0;
    {   std::lock_guard<std::mutex> g(g_enLock);
        auto it = g_enums.find(h);
        if (it != g_enums.end()) {
            Enumerator& e = it->second;
            uint32_t fit = e.itemSize ? size / e.itemSize : 0;
            while (n < fit && e.next < e.items.size()) { memcpy(g_base + buf + n * e.itemSize, e.items[e.next].data(), e.itemSize); e.next++; n++; }
        } }
    if (out) wr32(out, n);
    ctx.r3.u64 = finish(ov, n ? 0 : ERROR_NO_MORE_FILES, n);
}
// XamCreateEnumeratorHandle(user, app, open_msg, close_msg, extra_size, item_count, flags, handle*)
static void XamCreateEnumeratorHandle_(PPCContext& ctx, uint8_t*) {
    Enumerator e; e.priv = vm_alloc(std::max<uint32_t>(ctx.r7.u32, 16));
    uint32_t h = enum_create(std::move(e));
    wr32(ctx.r10.u32, h);
    ctx.r3.u64 = 0;
}
static void XamGetPrivateEnumStructureFromHandle_(PPCContext& ctx, uint8_t*) {
    std::lock_guard<std::mutex> g(g_enLock);
    auto it = g_enums.find(ctx.r3.u32);
    if (it == g_enums.end()) { ctx.r3.u64 = STATUS_INVALID_HANDLE; return; }
    wr32(ctx.r4.u32, it->second.priv);
    ctx.r3.u64 = 0;
}
static void empty_enumerator(PPCContext& ctx, uint32_t sizeOut, uint32_t handleOut, uint32_t itemSize) {
    Enumerator e; e.itemSize = itemSize;
    uint32_t h = enum_create(std::move(e));
    if (sizeOut) wr32(sizeOut, itemSize * 4);
    if (handleOut) wr32(handleOut, h);
    ctx.r3.u64 = 0;
}
// XamUserCreateAchievementEnumerator(title, user, xuid, flags, offset, count, size*, handle*)
// Each item is an XACHIEVEMENT_DETAILS: id, title*, description*, how to unlock*, image, gamerscore, FILETIME, flags. The game compares the
// list with the trophies in its save (BCSaveParam.LoadTrophy).
static void XamUserCreateAchievementEnumerator_(PPCContext& ctx, uint8_t*) {
    const uint32_t first = ctx.r7.u32, count = ctx.r8.u32, sizeOut = ctx.r9.u32, handleOut = ctx.r10.u32;
    static std::mutex lock; static std::map<uint32_t, std::array<uint32_t, 3>> text;   // the strings stay in guest memory, made once
    static uint32_t block = 0, used = 0, room = 0;
    Enumerator e; e.itemSize = 0x24;
    std::lock_guard<std::mutex> g(lock);
    static const bool kEmpty = getenv("ASURA_ACHEMPTY") != nullptr;          // test runs: an empty list, as before 2026-12-20
    static const std::vector<AchievementEntry> none;
    const auto& list = kEmpty ? none : ach_list();
    size_t have = 0;
    for (size_t i = first; i < list.size() && e.items.size() < count; i++) {
        const AchievementEntry& a = list[i];
        if (!text.count(a.id)) {
            std::array<uint32_t, 3> t{}; const std::string* s[3] = { &a.title, &a.unlocked, &a.locked };
            for (int k = 0; k < 3; k++) {
                wchar_t w[512]; int n = MultiByteToWideChar(CP_UTF8, 0, s[k]->c_str(), -1, w, 512); if (n <= 0) { w[0] = 0; n = 1; }
                if (used + n * 2 > room) { room = 0x10000; used = 0; block = vm_alloc(room); }
                t[k] = block + used; used += n * 2;
                for (int c = 0; c < n; c++) wr16(t[k] + c * 2, w[c]);
            }
            text[a.id] = t;
        }
        const uint64_t at = ach_unlocked_at(a.id);
        have += at != 0;
        const uint32_t v[9] = { a.id, text[a.id][0], text[a.id][1], text[a.id][2], a.image, a.gamerscore, at > 1 ? (uint32_t)(at >> 32) : 0, at > 1 ? (uint32_t)at : 0,
                                a.flags | (at ? 0x00030000u : 0u) };   // achieved, and achieved while online
        std::vector<uint8_t> item(0x24);
        for (int k = 0; k < 9; k++) { const uint32_t b = _byteswap_ulong(v[k]); memcpy(&item[k * 4], &b, 4); }
        e.items.push_back(std::move(item));
    }
    LOG("[ach] the game reads its list: %zu achievements from %u (asked for %u), %zu unlocked\n", e.items.size(), first, count, have);
    const uint32_t h = enum_create(std::move(e));
    if (sizeOut) wr32(sizeOut, 0x24 * std::max(count, 1u));
    if (handleOut) wr32(handleOut, h);
    ctx.r3.u64 = 0;
}
// XamUserCreateStatsEnumerator(title, user, xuid?, ... size*, handle* on the stack)
static void XamUserCreateStatsEnumerator_(PPCContext& ctx, uint8_t*) { empty_enumerator(ctx, ctx.r9.u32, ctx.r10.u32, 0x10); }

// ======================================================================== content: saves and DLC
static std::string saves_dir() {
    std::string s = data_root() + "\\saves"; CreateDirectoryA(s.c_str(), nullptr);
    // ASURA_SAVESEED=<file>: before the game first touches its save, copy this file over saves\SAVEDATA.DAT\SAVEDATA.DAT, so every test run
    // starts from the same state (saves_complete\SAVEDATA.DAT is the user's completed save, extracted from the CON package in the repo root).
    static bool seeded = false;
    if (!seeded) {
        seeded = true;
        if (const char* seed = getenv("ASURA_SAVESEED")) {
            const std::string dir = s + "\\SAVEDATA.DAT";
            CreateDirectoryA(dir.c_str(), nullptr);
            const BOOL ok = CopyFileA(seed, (dir + "\\SAVEDATA.DAT").c_str(), FALSE);
            LOG("[save] seeded %s from %s: %s\n", (dir + "\\SAVEDATA.DAT").c_str(), seed, ok ? "ok" : "FAILED");
        }
    }
    return s;
}
static std::string dlc_dir() { return data_root() + "\\game\\dlc"; }
static std::vector<uint8_t> content_item(uint32_t type, const std::string& file, const std::wstring& display) {
    std::vector<uint8_t> it(kContentDataSize, 0);
    *(uint32_t*)&it[0] = _byteswap_ulong(kDevice);
    *(uint32_t*)&it[4] = _byteswap_ulong(type);
    for (size_t k = 0; k < display.size() && k < 127; k++) *(uint16_t*)&it[8 + k * 2] = _byteswap_ushort((uint16_t)display[k]);
    memcpy(&it[0x108], file.data(), std::min<size_t>(file.size(), 42));
    return it;
}
static std::wstring utf8_to_wide(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(n, 0); MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
    return w;
}
static std::vector<std::vector<uint8_t>> list_content(uint32_t type) {
    std::vector<std::vector<uint8_t>> out;
    const bool dlc = type == 2;
    const std::string root = dlc ? dlc_dir() : saves_dir();
    WIN32_FIND_DATAA fd;
    HANDLE fh = FindFirstFileA((root + "\\*").c_str(), &fd);
    if (fh == INVALID_HANDLE_VALUE) return out;
    do {
        std::string n = fd.cFileName;
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || n == "." || n == ".." || n.size() > 42) continue;
        std::vector<uint8_t> item;
        if (dlc) {
            std::ifstream f(root + "\\" + n + ".name"); std::string disp; std::getline(f, disp);
            item = content_item(2, n, utf8_to_wide(disp.empty() ? n : disp));
        } else {
            item.assign(kContentDataSize, 0);
            std::ifstream f(root + "\\" + n + ".xcontent", std::ios::binary);
            if (!f.read((char*)item.data(), kContentDataSize)) item = content_item(type, n, utf8_to_wide(n));
            *(uint32_t*)&item[0] = _byteswap_ulong(kDevice);
            if (_byteswap_ulong(*(uint32_t*)&item[4]) != type) continue;
        }
        out.push_back(std::move(item));
    } while (FindNextFileA(fh, &fd));
    FindClose(fh);
    return out;
}
// XamContentCreateEnumerator(user, device, type, flags, items, size*, handle*)
static void XamContentCreateEnumerator_(PPCContext& ctx, uint8_t*) {
    uint32_t dev = ctx.r4.u32, type = ctx.r5.u32, items = ctx.r7.u32;
    Enumerator e; e.itemSize = kContentDataSize;
    if (dev == kDevice || dev == 0) e.items = list_content(type);
    LOG("[content] enumerate type=%08X device=%u -> %zu items lr=%08X\n", type, dev, e.items.size(), (uint32_t)ctx.lr);
    uint32_t h = enum_create(std::move(e));
    if (ctx.r8.u32) wr32(ctx.r8.u32, std::max<uint32_t>(items, 1) * kContentDataSize);
    if (ctx.r9.u32) wr32(ctx.r9.u32, h);
    ctx.r3.u64 = 0;
}
static bool content_folder(uint32_t data, std::string& dir, bool& dlc) {
    char nm[43] = {}; memcpy(nm, g_base + data + 0x108, 42);
    std::string f = nm;
    if (f.empty() || f.find("..") != std::string::npos || f.find_first_of("\\/:*?\"<>|") != std::string::npos) return false;
    dlc = rd32(data + 4) == 2;
    dir = (dlc ? dlc_dir() : saves_dir()) + "\\" + f;
    return true;
}
// XamContentCreateEx(user, root, data*, flags, disposition*, license*, cache_size, content_size, overlapped* [stack])
// flags & 0xF: 1 create new, 2 create always, 3 open existing, 4 open always, 5 truncate existing
static void XamContentCreateEx_(PPCContext& ctx, uint8_t*) {
    std::string root = guest_cstr(ctx.r4.u32, 64);
    uint32_t data = ctx.r5.u32, flags = ctx.r6.u32, dispOut = ctx.r7.u32, licOut = ctx.r8.u32, ov = rd32(ctx.r1.u32 + 0x54), mode = flags & 0xF;
    std::string dir; bool dlc = false; uint32_t status = 0, disp = 0;
    if (!content_folder(data, dir, dlc)) status = 87;
    else {
        bool exists = GetFileAttributesA(dir.c_str()) != INVALID_FILE_ATTRIBUTES;
        if (dlc) {
            if (!exists) status = 2; else { disp = 2; content_mount(root, dir, false); }
        } else if (mode == 1 && exists) status = 183;
        else if ((mode == 3 || mode == 5) && !exists) status = 2;
        else {
            if (exists && (mode == 2 || mode == 5)) { std::error_code ec; std::filesystem::remove_all(dir, ec); exists = false; }
            if (!exists) CreateDirectoryA(dir.c_str(), nullptr);
            disp = exists ? 2 : 1;
            std::string meta = dir + ".xcontent";
            if (!exists || GetFileAttributesA(meta.c_str()) == INVALID_FILE_ATTRIBUTES) {
                std::ofstream f(meta, std::ios::binary); f.write((const char*)gp(data), kContentDataSize);
            }
            content_mount(root, dir, true);
        }
    }
    if (!dlc && status == 0 && mode == 3) ach_save_loaded();     // the save opened to be read (it is written with mode 2)
    LOG("[content] create root=%s folder=%s flags=%X -> %u lr=%08X\n", root.c_str(), dir.c_str(), flags, status, (uint32_t)ctx.lr);
    if (dispOut) wr32(dispOut, disp);
    if (licOut) wr32(licOut, 0xFFFFFFFF);
    ctx.r3.u64 = finish(ov, status);
}
static void XamContentClose_(PPCContext& ctx, uint8_t*) { content_unmount(guest_cstr(ctx.r3.u32, 64)); ctx.r3.u64 = finish(ctx.r4.u32, 0); }
static void XamContentDelete_(PPCContext& ctx, uint8_t*) {
    std::string dir; bool dlc; uint32_t st = 87;
    if (content_folder(ctx.r4.u32, dir, dlc) && !dlc) { std::error_code ec; st = std::filesystem::remove_all(dir, ec) ? 0 : 2; std::filesystem::remove(dir + ".xcontent", ec); }
    ctx.r3.u64 = finish(ctx.r5.u32, st);
}
static void XamContentGetCreator_(PPCContext& ctx, uint8_t*) {
    std::string dir; bool dlc; uint32_t st = 2;
    if (content_folder(ctx.r4.u32, dir, dlc) && GetFileAttributesA(dir.c_str()) != INVALID_FILE_ATTRIBUTES) {
        st = 0;
        if (ctx.r5.u32) wr32(ctx.r5.u32, dlc ? 0 : 1);
        if (ctx.r6.u32) wr64(ctx.r6.u32, dlc ? 0 : kXuid);
    }
    ctx.r3.u64 = finish(ctx.r7.u32, st);
}
static void XamContentGetDeviceState_(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = finish(ctx.r4.u32, ctx.r3.u32 == kDevice ? 0 : ERROR_DEVICE_NOT_CONNECTED); }
// XamContentGetDeviceData(device, X_CONTENT_DEVICE_DATA*): {u32 id; u32 type; u64 total; u64 free; wchar name[28]}
static void XamContentGetDeviceData_(PPCContext& ctx, uint8_t*) {
    uint32_t out = ctx.r4.u32;
    if (ctx.r3.u32 != kDevice) { ctx.r3.u64 = ERROR_DEVICE_NOT_CONNECTED; return; }
    memset(g_base + out, 0, 0x50);
    wr32(out, kDevice); wr32(out + 4, 1); wr64(out + 8, 0x400000000ull); wr64(out + 16, 0x200000000ull);
    const char* n = "Hard Drive"; for (int k = 0; n[k]; k++) wr16(out + 0x18 + k * 2, (uint16_t)n[k]);
    ctx.r3.u64 = 0;
}
static void XamContentGetLicenseMask_(PPCContext& ctx, uint8_t*) { if (ctx.r3.u32) wr32(ctx.r3.u32, 0xFFFFFFFF); ctx.r3.u64 = finish(ctx.r4.u32, 0); }
static void notify_system_ui();
// XamShowDeviceSelectorUI(user, type, flags, bytes, device*, overlapped*): picks the hard drive
static void XamShowDeviceSelectorUI_(PPCContext& ctx, uint8_t*) {
    if (ctx.r7.u32) wr32(ctx.r7.u32, kDevice);
    ctx.r3.u64 = finish(ctx.r8.u32, 0);
    notify_system_ui();
}

// ======================================================================== notifications
// A listener is a handle whose object is signalled while its queue holds notifications.
struct Listener { uint64_t mask; std::deque<std::pair<uint32_t, uint32_t>> q; uint32_t obj; };
static std::mutex g_ntLock;
static std::unordered_map<uint32_t, Listener> g_listeners;
static void XamNotifyCreateListener_(PPCContext& ctx, uint8_t*) {
    uint32_t obj = ob_create(0, 0, 0x10), h = handle_create(obj);
    Listener l{ ctx.r3.u64, {}, obj };
    if (l.mask & 1) {   // system area: the profile is signed in, the storage device is present, the guide is closed
        l.q.push_back({ 0x0000000A, 1 });   // XN_SYS_SIGNINCHANGED
        l.q.push_back({ 0x0000000B, 0 });   // XN_SYS_STORAGEDEVICESCHANGED
        l.q.push_back({ 0x00000009, 0 });   // XN_SYS_UI
    }
    if (!l.q.empty()) { wr32(obj + 4, 1); ob_signal_changed(); }
    std::lock_guard<std::mutex> g(g_ntLock); g_listeners[h] = l;
    LOG("[xam] notification listener %08X mask=%llX\n", h, (unsigned long long)l.mask);
    ctx.r3.u64 = h;
}
// XNotifyGetNext(handle, match_id, id*, param*)
static void XNotifyGetNext_(PPCContext& ctx, uint8_t*) {
    std::lock_guard<std::mutex> g(g_ntLock);
    auto it = g_listeners.find(ctx.r3.u32);
    if (it == g_listeners.end()) { ctx.r3.u64 = 0; return; }
    auto& q = it->second.q;
    uint32_t match = ctx.r4.u32;
    for (auto i = q.begin(); i != q.end(); ++i) {
        if (match && i->first != match) continue;
        if (ctx.r5.u32) wr32(ctx.r5.u32, i->first);
        if (ctx.r6.u32) wr32(ctx.r6.u32, i->second);
        LOG("[xam] notification %08X param %08X\n", i->first, i->second);
        q.erase(i);
        if (q.empty()) wr32(it->second.obj + 4, 0);
        ctx.r3.u64 = 1; return;
    }
    ctx.r3.u64 = 0;
}
// Every system dialog the game opens is answered at once, but the game still has to hear that the system UI opened and closed:
// UE3 ignores pad input while it believes the guide or a system dialog is up (XN_SYS_UI 1 ... 0). Without this the main menu
// stopped responding after the "saved data does not exist" message box.
static void notify_system_ui() {
    std::lock_guard<std::mutex> g(g_ntLock);
    for (auto& [h, l] : g_listeners) {
        if (!(l.mask & 1)) continue;
        l.q.push_back({ 0x00000009, 1 });
        l.q.push_back({ 0x00000009, 0 });
        wr32(l.obj + 4, 1);
    }
    ob_signal_changed();
}

// ======================================================================== system UI
static void XamShowMessageBoxUI_(PPCContext& ctx, uint8_t*) {
    // (user, title, text, button_count, buttons*, focus, flags, result*, overlapped* [stack]): the first button is chosen
    std::string text; for (uint32_t p = ctx.r5.u32; p && rd16(p); p += 2) text += (char)rd16(p);
    fprintf(stderr, "[ui] message box: %s\n", text.c_str());
    if (ctx.r10.u32) wr32(ctx.r10.u32, 0);
    ctx.r3.u64 = finish(rd32(ctx.r1.u32 + 0x54), 0);
    notify_system_ui();
}
static void XamShowMessageBoxUIEx_(PPCContext& ctx, uint8_t* b) { XamShowMessageBoxUI_(ctx, b); }
static void XamShowKeyboardUI_(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = finish(rd32(ctx.r1.u32 + 0x54), 1223); notify_system_ui(); }   // ERROR_CANCELLED
static void XamShowSigninUI_(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = 0; notify_system_ui(); }
static void XamShowDirtyDiscErrorUI_(PPCContext& ctx, uint8_t*) {
    fprintf(stderr, "[ui] dirty disc error (a game file could not be read) lr=%08X\n", (uint32_t)ctx.lr); fflush(stderr);
    TerminateProcess(GetCurrentProcess(), 6);
}
static void UiUnavailable_(PPCContext& ctx, uint8_t*) { LOG("[ui] system UI not available lr=%08X\n", (uint32_t)ctx.lr); ctx.r3.u64 = 0; }

// ======================================================================== messages, loader, tasks, misc
// XMsgInProcessCall(app, message, buffer*, size)
static void XMsgInProcessCall_(PPCContext& ctx, uint8_t*) {
    uint32_t app = ctx.r3.u32, msg = ctx.r4.u32, buf = ctx.r5.u32;
    LOG("[xmsg] in-process app=%X msg=%08X buf=%08X\n", app, msg, buf);
    if (app == 0xFA && msg == 0x0007001B && buf) {   // XMP GetPlaybackController: the title controls the music
        if (uint32_t c = rd32(buf + 4)) wr32(c, 0);
        if (uint32_t l = rd32(buf + 8)) wr32(l, 0);
        ctx.r3.u64 = 0; return;
    }
    // other media player calls are accepted and ignored; anything else fails. The result is an HRESULT: a positive Win32 code reads as success.
    ctx.r3.u64 = (app == 0xFA) ? 0 : 0x80070490u;   // HRESULT_FROM_WIN32(ERROR_NOT_FOUND)
    if (app != 0xFA) fprintf(stderr, "[xmsg] unsupported in-process call app=%X msg=%08X lr=%08X\n", app, msg, (uint32_t)ctx.lr);
}
static void xmsg_start(PPCContext& ctx, uint32_t app, uint32_t msg, uint32_t ov, uint32_t buf, uint32_t size) {
    if (app == 0xFB && msg == 0x000B0008 && buf) {               // XGIUserWriteAchievements: {count, array}, each {user, achievement id}
        const uint32_t n = std::min(rd32(buf), 64u), a = rd32(buf + 4);
        for (uint32_t i = 0; i < n && a; i++) ach_written(rd32(a + 8 * i + 4));
    }
    uint32_t st = (app == 0xFB || app == 0xFA || app == 0xF7) ? 0 : ERROR_NOT_FOUND;
    LOG("[xmsg] start app=%X msg=%08X buf=%08X size=%X -> %X\n", app, msg, buf, size, st);
    ctx.r3.u64 = finish(ov, st);
}
static void XMsgStartIORequest_(PPCContext& ctx, uint8_t*) { xmsg_start(ctx, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32); }
static void XMsgStartIORequestEx_(PPCContext& ctx, uint8_t*) { xmsg_start(ctx, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32); }
static void XMsgCompleteIORequest_(PPCContext& ctx, uint8_t*) { complete_overlapped(ctx.r3.u32, ctx.r4.u32, ctx.r6.u32); wr32(ctx.r3.u32 + 0x18, ctx.r5.u32); ctx.r3.u64 = 0; }
// XamGetOverlappedResult(overlapped*, length*, wait)
static void XamGetOverlappedResult_(PPCContext& ctx, uint8_t*) {
    uint32_t ov = ctx.r3.u32, st = rd32(ov);
    if (st == ERROR_IO_PENDING && ctx.r5.u32) {
        if (uint32_t ev = rd32(ov + 0x0C)) { uint32_t o = handle_object(ev); if (o) ke_wait(&o, 1, true, 0, false); }
        st = rd32(ov);
    }
    if (ctx.r4.u32) wr32(ctx.r4.u32, rd32(ov + 4));
    ctx.r3.u64 = st;
}
static void XamLoaderGetLaunchDataSize_(PPCContext& ctx, uint8_t*) { if (ctx.r3.u32) wr32(ctx.r3.u32, 0); ctx.r3.u64 = ERROR_NOT_FOUND; }
static void XamLoaderGetLaunchData_(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = ERROR_NOT_FOUND; }
static void XamLoaderLaunchTitle_(PPCContext& ctx, uint8_t*) { fprintf(stderr, "[exit] title asked to leave\n"); fflush(stderr); TerminateProcess(GetCurrentProcess(), 0); }
// XamTaskSchedule(callback, context, unknown, handle*): runs callback(context) on a new guest thread
static void XamTaskSchedule_(PPCContext& ctx, uint8_t*) {
    uint32_t cb = ctx.r3.u32, arg = ctx.r4.u32, hp = ctx.r6.u32;
    uint32_t obj = ob_create(0, 0, 0x10), h = handle_create(obj);
    if (hp) wr32(hp, h);
    LOG("[xam] task %08X(%08X)\n", cb, arg);
    std::thread([cb, arg, obj] {
        GuestHostThread t = make_host_guest_thread("xam task");
        PPCContext c{}; void guest_fp_init(PPCContext&); guest_fp_init(c);
        bind_guest_thread(c, t); c.r3.u64 = arg;
        call_guest(c, cb);
        wr32(obj + 4, 1); ob_signal_changed();
    }).detach();
    ctx.r3.u64 = 0;
}
static void XamTaskCloseHandle_(PPCContext& ctx, uint8_t*) { handle_close(ctx.r3.u32); ctx.r3.u64 = 0; }
// XamAlloc(flags, size, out*)
static void XamAlloc_(PPCContext& ctx, uint8_t*) {
    uint32_t a = (ctx.r3.u32 & 0x00100000) ? phys_alloc(ctx.r4.u32, 0x1000) : vm_alloc(ctx.r4.u32);
    if (ctx.r5.u32) wr32(ctx.r5.u32, a);
    ctx.r3.u64 = a ? 0 : 0x8007000E;
}
uint32_t g_executionInfoGuest = 0;   // main.cpp: the XEX execution info header in guest memory
static void XamGetExecutionId_(PPCContext& ctx, uint8_t*) { if (ctx.r3.u32) wr32(ctx.r3.u32, g_executionInfoGuest); ctx.r3.u64 = 0; }
static void XamGetSystemVersion_(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = 0x20096B00; }
static void XGetAVPack_(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = 6; }
int settings_xlanguage();   // options.cpp: the launcher / asura.ini choice
static void XGetLanguage_(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = (uint64_t)settings_xlanguage(); }
static void XGetGameRegion_(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = 0xFFFF; }
// XGetVideoMode(XVIDEO_MODE*)
static void XGetVideoMode_(PPCContext& ctx, uint8_t*) {
    uint32_t p = ctx.r3.u32;
    if (!p) return;
    memset(g_base + p, 0, 0x30);
    wr32(p, 1280); wr32(p + 4, 720); wr32(p + 8, 0); wr32(p + 0xC, 1); wr32(p + 0x10, 1); wr32(p + 0x14, 0x42700000);   // 60.0f
    wr32(p + 0x18, 1); wr32(p + 0x1C, 0x4A); wr32(p + 0x20, 1);
}
static void XNetLogonGetTitleID_(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = kTitleId; }

// ======================================================================== network: offline
static void NetDll_WSAStartup_(PPCContext& ctx, uint8_t*) {
    if (uint32_t p = ctx.r5.u32) { memset(g_base + p, 0, 400); wr16(p, 0x0202); wr16(p + 2, 0x0202); }
    ctx.r3.u64 = 0;
}
static void NetDll_XNetRandom_(PPCContext& ctx, uint8_t*) {
    static std::mt19937 rng{ std::random_device{}() };
    for (uint32_t i = 0; i < ctx.r5.u32; i++) g_base[ctx.r4.u32 + i] = (uint8_t)rng();
    ctx.r3.u64 = 0;
}
static void NetDll_WSACreateEvent_(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = handle_create(ob_create(0, 0, 0x10)); }
static void NetDll_inet_addr_(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = 0xFFFFFFFF; }
static void NetDll_XNetGetTitleXnAddr_(PPCContext& ctx, uint8_t*) { if (ctx.r4.u32) memset(g_base + ctx.r4.u32, 0, 0x24); ctx.r3.u64 = 1; }   // XNET_GET_XNADDR_PENDING... none
static void SocketError_(PPCContext& ctx, uint8_t*) { ctx.r3.s64 = -1; }
static void WSAError_(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = 10050; }   // WSAENETDOWN
static void Zero_(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = 0; }
static void NotFound_(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = ERROR_NOT_FOUND; }
static void Failure_(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = 0x80004005; }

void register_xam_imports() {
    register_import("XamInputGetState", XamInputGetState_);
    register_import("XamInputSetState", XamInputSetState_);
    register_import("XamInputGetCapabilities", XamInputGetCapabilities_);

    register_import("XamUserGetSigninState", XamUserGetSigninState_);
    register_import("XamUserGetXUID", XamUserGetXUID_);
    register_import("XamUserGetName", XamUserGetName_);
    register_import("XamUserGetSigninInfo", XamUserGetSigninInfo_);
    register_import("XamUserCheckPrivilege", XamUserCheckPrivilege_);
    register_import("XamUserAreUsersFriends", XamUserAreUsersFriends_);
    register_import("XamUserGetMembershipTierFromXUID", XamUserGetMembershipTierFromXUID_);
    register_import("XamUserGetOnlineCountryFromXUID", XamUserGetOnlineCountryFromXUID_);
    register_import("XamUserReadProfileSettings", XamUserReadProfileSettings_);
    register_import("XamUserWriteProfileSettings", XamUserWriteProfileSettings_);
    register_import("XamUserGetDeviceContext", Zero_);

    register_import("XamEnumerate", XamEnumerate_);
    register_import("XamCreateEnumeratorHandle", XamCreateEnumeratorHandle_);
    register_import("XamGetPrivateEnumStructureFromHandle", XamGetPrivateEnumStructureFromHandle_);
    register_import("XamUserCreateAchievementEnumerator", XamUserCreateAchievementEnumerator_);
    register_import("XamUserCreateStatsEnumerator", XamUserCreateStatsEnumerator_);

    register_import("XamContentCreateEnumerator", XamContentCreateEnumerator_);
    register_import("XamContentCreateEx", XamContentCreateEx_);
    register_import("XamContentClose", XamContentClose_);
    register_import("XamContentDelete", XamContentDelete_);
    register_import("XamContentGetCreator", XamContentGetCreator_);
    register_import("XamContentGetDeviceState", XamContentGetDeviceState_);
    register_import("XamContentGetDeviceData", XamContentGetDeviceData_);
    register_import("XamContentGetLicenseMask", XamContentGetLicenseMask_);
    register_import("XamShowDeviceSelectorUI", XamShowDeviceSelectorUI_);

    register_import("XamNotifyCreateListener", XamNotifyCreateListener_);
    register_import("XNotifyGetNext", XNotifyGetNext_);
    register_import("XNotifyPositionUI", Zero_);

    register_import("XamShowMessageBoxUI", XamShowMessageBoxUI_);
    register_import("XamShowMessageBoxUIEx", XamShowMessageBoxUIEx_);
    register_import("XamShowKeyboardUI", XamShowKeyboardUI_);
    register_import("XamShowSigninUI", XamShowSigninUI_);
    register_import("XamShowDirtyDiscErrorUI", XamShowDirtyDiscErrorUI_);
    for (const char* n : { "XamShowFriendsUI", "XamShowMessagesUI", "XamShowQuickChatUI", "XamShowAchievementsUI", "XamShowPlayerReviewUI",
                           "XamShowMarketplaceUI", "XamShowPlayersUI", "XamShowMessageComposeUI", "XamShowGameInviteUI", "XamShowFriendRequestUI",
                           "XamShowGamerCardUIForXUID", "XamShowCustomMessageComposeUI", "XamShowCustomPlayerListUI" })
        register_import(n, UiUnavailable_);

    register_import("XMsgInProcessCall", XMsgInProcessCall_);
    register_import("XMsgStartIORequest", XMsgStartIORequest_);
    register_import("XMsgStartIORequestEx", XMsgStartIORequestEx_);
    register_import("XMsgCompleteIORequest", XMsgCompleteIORequest_);
    register_import("XMsgCancelIORequest", Zero_);
    register_import("XamGetOverlappedResult", XamGetOverlappedResult_);
    register_import("XamLoaderGetLaunchDataSize", XamLoaderGetLaunchDataSize_);
    register_import("XamLoaderGetLaunchData", XamLoaderGetLaunchData_);
    register_import("XamLoaderLaunchTitle", XamLoaderLaunchTitle_);
    register_import("XamLoaderTerminateTitle", XamLoaderLaunchTitle_);
    register_import("XamTaskSchedule", XamTaskSchedule_);
    register_import("XamTaskCloseHandle", XamTaskCloseHandle_);
    register_import("XamTaskShouldExit", Zero_);
    register_import("XamAlloc", XamAlloc_);
    register_import("XamFree", Zero_);
    register_import("XamGetExecutionId", XamGetExecutionId_);
    register_import("XamGetSystemVersion", XamGetSystemVersion_);
    register_import("XGetAVPack", XGetAVPack_);
    register_import("XGetLanguage", XGetLanguage_);
    register_import("XGetGameRegion", XGetGameRegion_);
    register_import("XGetVideoMode", XGetVideoMode_);
    register_import("XNetLogonGetTitleID", XNetLogonGetTitleID_);
    register_import("XamVoiceCreate", Failure_);
    register_import("XamVoiceHeadsetPresent", Zero_);
    register_import("XamVoiceSubmitPacket", Zero_);
    register_import("XamVoiceClose", Zero_);
    register_import("XamVoiceIsActiveProcess", Zero_);
    register_import("XamSessionCreateHandle", Failure_);
    register_import("XamSessionRefObjByHandle", Failure_);
    register_import("XamWriteGamerTile", NotFound_);
    register_import("XamReadTileToTexture", NotFound_);

    register_import("NetDll_WSAStartup", NetDll_WSAStartup_);
    register_import("NetDll_WSACleanup", Zero_);
    register_import("NetDll_XNetStartup", Zero_);
    register_import("NetDll_XNetCleanup", Zero_);
    register_import("NetDll_XNetRandom", NetDll_XNetRandom_);
    register_import("NetDll_WSACreateEvent", NetDll_WSACreateEvent_);
    register_import("NetDll_WSAGetLastError", WSAError_);
    register_import("NetDll_WSASetLastError", Zero_);
    register_import("NetDll_inet_addr", NetDll_inet_addr_);
    register_import("NetDll_XNetGetTitleXnAddr", NetDll_XNetGetTitleXnAddr_);
    register_import("NetDll_XNetGetEthernetLinkStatus", Zero_);   // no link
    register_import("NetDll_closesocket", Zero_);
    register_import("NetDll_XNetSetSystemLinkPort", Zero_);
    for (const char* n : { "NetDll_socket", "NetDll_ioctlsocket", "NetDll_setsockopt", "NetDll_getsockopt", "NetDll_getsockname", "NetDll_bind",
                           "NetDll_connect", "NetDll_listen", "NetDll_accept", "NetDll_select", "NetDll_recv", "NetDll_recvfrom", "NetDll_send", "NetDll_sendto" })
        register_import(n, SocketError_);
    for (const char* n : { "NetDll_XNetRegisterKey", "NetDll_XNetUnregisterKey", "NetDll_XNetXnAddrToInAddr", "NetDll_XNetServerToInAddr",
                           "NetDll_XNetInAddrToXnAddr", "NetDll_XNetUnregisterInAddr", "NetDll_XNetConnect", "NetDll_XNetDnsLookup", "NetDll_XNetDnsRelease",
                           "NetDll_XNetQosListen", "NetDll_XNetQosLookup", "NetDll_XNetQosRelease", "NetDll_XNetQosGetListenStats" })
        register_import(n, WSAError_);
}
