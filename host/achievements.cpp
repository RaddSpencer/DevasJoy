// Achievements through RecompLauncher (Recomp Achievements, thirdparty\recompachievements). The game's own Xbox 360 achievements: its
// XGIUserWriteAchievements call reaches xam.cpp, which hands the ids here; the names come from the achievement table in the player's own
// executable. Started without RecompLauncher every library call does nothing, and only the unlock file below is kept.
//
// The unlock file: <data root>\achievements\43430817.toml, in the format ReXGlue games use ([unlocked.<id>] with a filetime). RecompLauncher
// reads that file too, and its Reset sets it aside, so achievements can then be earned again. The console kept these per profile: an
// achievement already in the file isn't reported again when the game writes it again.
//
// Calls into the library are made on the renderer's swap thread only (ach_frame), after ach_init on the main thread.
// Testing: RL_ACH_TEST=1 (without the launcher) writes what would be sent to rl_achievements_test.log.
#include "kernel.h"
#include "achievements.h"
#include "version.h"
#include "rl_achievements.h"
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <vector>

std::string data_root();
extern uint32_t g_xexHeaderGuest;                // kernel.cpp
bool title_screen_active();                      // kfile.cpp
int settings_xlanguage();                        // options.cpp
bool story_invincible(); bool story_qteskip(); int story_burst_start(); std::string current_map();   // uescript.cpp
extern std::atomic<uint32_t> g_mapOpens;

namespace {
constexpr uint32_t kResourceInfo = 0x000002FF;   // XEX header: name[8], address, size per resource
constexpr const char* kTitle = "43430817";

std::mutex g_lock;
std::vector<uint32_t> g_written;                 // ids the game wrote since the last frame
std::atomic<bool> g_loaded{ false };             // the game opened its save since the last frame
std::map<uint32_t, uint64_t> g_have;             // id -> FILETIME (written on the swap thread, under g_lock)
std::map<uint32_t, std::string> g_names;
std::vector<AchievementEntry> g_list;            // the table, for the game's own reading of it (set at init)
bool g_ready = false;

std::string unlock_path() { return data_root() + "\\achievements\\" + kTitle + ".toml"; }

void load_unlocks() {
    FILE* f = fopen(unlock_path().c_str(), "r");
    if (!f) return;
    char line[256]; uint32_t cur = 0;
    while (fgets(line, sizeof line, f)) {
        unsigned id; unsigned long long t;
        if (sscanf(line, " [unlocked.%u]", &id) == 1) { cur = id; g_have.emplace(id, 0); }
        else if (line[0] == '[') cur = 0;
        else if (cur && sscanf(line, " filetime = %llu", &t) == 1) g_have[cur] = t;
    }
    fclose(f);
}
void save_unlocks() {
    const std::string p = unlock_path(), tmp = p + ".tmp";
    CreateDirectoryA((data_root() + "\\achievements").c_str(), nullptr);
    FILE* f = fopen(tmp.c_str(), "w");
    bool ok = f != nullptr;
    if (f) {
        for (const auto& [id, t] : g_have) fprintf(f, "[unlocked.%u]\nfiletime = %llu\n\n", id, (unsigned long long)t);
        ok = !ferror(f); if (fclose(f)) ok = false;
    }
    if (!ok || !MoveFileExA(tmp.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING)) fprintf(stderr, "[ach] cannot write %s\n", p.c_str());
}

uint16_t be16(const uint8_t* p) { return (uint16_t)(p[0] << 8 | p[1]); }
uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

// One entry of an XDBF file: magic, version, entry table size and count, free table size and count, then 18-byte entries.
bool xdbf_entry(const uint8_t* d, size_t size, uint16_t ns, uint64_t id, const uint8_t*& out, size_t& len) {
    const uint64_t base = 24 + (uint64_t)be32(d + 8) * 18 + (uint64_t)be32(d + 16) * 8;
    const uint32_t count = be32(d + 12);
    if (24 + (uint64_t)count * 18 > size) return false;
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t* e = d + 24 + 18 * (size_t)i;
        if (be16(e) != ns || ((uint64_t)be32(e + 2) << 32 | be32(e + 6)) != id) continue;
        const uint64_t at = base + be32(e + 10), n = be32(e + 14);
        if (at + n > size) return false;
        out = d + at; len = (size_t)n;
        return true;
    }
    return false;
}

// The game's list, in English: the site keeps one list for all players of the game.
void define_achievements() {
    const uint32_t hdr = g_xexHeaderGuest, n = rd32(hdr + 0x14);
    const uint8_t* d = nullptr; size_t size = 0;
    for (uint32_t i = 0; i < n && !d; i++) {
        if (rd32(hdr + 0x18 + i * 8) != kResourceInfo) continue;
        const uint32_t v = hdr + rd32(hdr + 0x1C + i * 8), bytes = rd32(v);
        for (uint32_t o = 4; o + 16 <= bytes; o += 16)
            if (!memcmp(gp(v + o), kTitle, 8)) { d = gp(rd32(v + o + 8)); size = rd32(v + o + 12); }
    }
    const uint8_t *ach = nullptr, *str = nullptr; size_t achLen = 0, strLen = 0;
    if (!d || size < 24 || memcmp(d, "XDBF", 4) || !xdbf_entry(d, size, 1, 0x58414348 /* XACH */, ach, achLen) || achLen < 14 ||
        !xdbf_entry(d, size, 3, 1 /* English */, str, strLen) || strLen < 14) { fprintf(stderr, "[ach] the game's achievement table was not found\n"); return; }
    auto strings = [](const uint8_t* s, size_t bytes) {
        std::map<uint16_t, std::string> t;
        size_t p = 14;
        for (int i = be16(s + 12); i > 0 && p + 4 <= bytes; i--) {
            const size_t len = be16(s + p + 2);
            if (p + 4 + len > bytes) break;
            t[be16(s + p)] = std::string((const char*)s + p + 4, len);
            p += 4 + len;
        }
        return t;
    };
    std::map<uint16_t, std::string> text = strings(str, strLen), own = text;   // own: in the language the game runs in, for the game
    if (xdbf_entry(d, size, 3, (uint64_t)settings_xlanguage(), str, strLen) && strLen >= 14) own = strings(str, strLen);
    const int count = be16(ach + 12);
    for (int i = 0; i < count && 14 + 36 * (size_t)(i + 1) <= achLen; i++) {
        const uint8_t* a = ach + 14 + 36 * (size_t)i;
        std::string title = text[be16(a + 2)], desc = text[be16(a + 4)];
        while (!desc.empty() && desc.back() == ' ') desc.pop_back();
        g_names[be16(a)] = title;
        g_list.push_back({ be16(a), be32(a + 8), be16(a + 12), be32(a + 16), own[be16(a + 2)], own[be16(a + 4)], own[be16(a + 6)] });
        rl_ach_native_define(be16(a), title.c_str(), desc.c_str(), be16(a + 12));
    }
    LOG("[ach] %zu achievements in the game's table\n", g_names.size());
}

// Why unlocks can't be Ranked right now, or null: Story Mode, a Burst gauge that starts filled, or a test run that plays by itself.
const char* casual_reason() {
    static const char* const kTest = [] {
        auto on = [](const char* n) { const char* e = getenv(n); return e && *e && strcmp(e, "0") != 0; };
        return on("ASURA_AUTOPILOT") || on("ASURA_INPUTPLAY") || on("ASURA_SAVESEED") ? "test_run" : nullptr;
    }();
    if (kTest) return kTest;
    if (story_invincible() || story_qteskip()) return "story_mode";
    if (story_burst_start() > 0) return "burst_start";
    return nullptr;
}

std::string presence() {
    if (title_screen_active()) return "Title screen";
    static const std::map<std::string, const char*> kEpisodes = {
        { "BC-S000", "1" }, { "BC-S010", "2" }, { "BC-S020", "3" }, { "BC-S030", "4" }, { "BC-S040", "5" }, { "BC-S050", "6" }, { "BC-S060", "7" },
        { "BC-S070", "8" }, { "BC-S080", "9" }, { "BC-S100", "10" }, { "BC-S110", "11" }, { "BC-S120", "11.5" }, { "BC-S130", "12" }, { "BC-S140", "13" },
        { "BC-S150", "14" }, { "BC-S160", "15" }, { "BC-S170", "15.5" }, { "BC-S180", "16" }, { "BC-S190", "17" }, { "BC-S200", "18" }, { "BC-S210", "19" },
        { "BC-S220", "20" }, { "BC-S230", "21" }, { "BC-S250", "22" } };
    const std::string map = current_map();
    if (map == "BC-S260") return "Lost Episode 1";
    if (map == "BC-S270") return "Lost Episode 2";
    const auto it = kEpisodes.find(map);
    return it == kEpisodes.end() ? "" : std::string("Episode ") + it->second;
}
}  // namespace

// Once at start, when the executable's image and header are in guest memory.
void ach_init() {
    load_unlocks();
    rl_ach_set_info("", ASURA_VERSION);                                    // no id: the launcher knows which game it started
    define_achievements();
    const int connected = rl_ach_init("x360", nullptr, nullptr);
    for (const auto& [id, t] : g_have) rl_ach_native_earlier(id);
    g_ready = true;
    LOG("[ach] %s; %zu unlocked before\n", connected ? "connected to RecompLauncher" : getenv("RL_SESSION") ? "RecompLauncher's channel is not there yet" : "not started by RecompLauncher", g_have.size());
}

// Any thread: XGIUserWriteAchievements, XamContentCreateEx.
void ach_written(uint32_t id) { std::lock_guard<std::mutex> lk(g_lock); g_written.push_back(id); }
void ach_save_loaded() { g_loaded = true; }
const std::vector<AchievementEntry>& ach_list() { return g_list; }
uint64_t ach_unlocked_at(uint32_t id) { std::lock_guard<std::mutex> lk(g_lock); const auto it = g_have.find(id); return it == g_have.end() ? 0 : std::max<uint64_t>(it->second, 1); }

// Once per frame from the renderer's swap (options.cpp).
void ach_frame() {
    if (!g_ready) return;
    static int wasConnected = 0; static std::string said;
    static uint32_t frame = 0;
    const int connected = rl_ach_connected();
    if (connected != wasConnected) {                                         // a new connection hears it again
        wasConnected = connected;
        if (connected) said.clear();
        LOG("[ach] %s RecompLauncher\n", connected ? "connected to" : "disconnected from");
    }
    if (const char* why = casual_reason(); why && said != why) { said = why; rl_ach_casual(why); LOG("[ach] casual: %s\n", why); }
    // The game reads its save once, at start, and grants what the save has earned later, when its menu opens: longer after the load than the
    // launcher allows for. So until an episode is started, an unlock is said to come from the save (Casual), like one right after the load.
    static bool fromSave = false; static uint32_t opens = 0;
    if (g_loaded.exchange(false)) { rl_ach_save_loaded(); fromSave = true; opens = g_mapOpens.load(); LOG("[ach] save loaded\n"); }
    if (fromSave && g_mapOpens.load() != opens) fromSave = false;
    std::vector<uint32_t> ids;
    { std::lock_guard<std::mutex> lk(g_lock); ids.swap(g_written); }
    bool changed = false;
    for (uint32_t id : ids) {
        const auto name = g_names.find(id);
        const bool had = g_have.count(id) != 0;
        LOG("[ach] the game wrote achievement %u (%s)%s\n", id, name == g_names.end() ? "not in its table" : name->second.c_str(), had ? ", already unlocked" : "");
        if (had || name == g_names.end()) continue;
        FILETIME ft; GetSystemTimeAsFileTime(&ft);
        std::lock_guard<std::mutex> lk(g_lock);
        g_have[id] = (uint64_t)ft.dwHighDateTime << 32 | ft.dwLowDateTime;
        if (fromSave && !changed) rl_ach_save_loaded();
        rl_ach_native(id);
        changed = true;
    }
    if (changed) save_unlocks();
    if (frame++ % 60 == 0) { const std::string p = presence(); if (!p.empty()) rl_ach_presence(p.c_str()); }
    rl_ach_frame();
}

void ach_shutdown() { if (g_ready) rl_ach_shutdown(); g_ready = false; }
