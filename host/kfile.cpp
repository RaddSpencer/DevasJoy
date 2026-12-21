// xboxkrnl file system. game:\, d:\ and \Device\Cdrom0\ are the unpacked disc (game\disc, read only). Mounted content roots
// (saves, DLC) come from XamContentCreateEx; symbolic links from ObCreateSymbolicLink. Ported from the BCR2 host.
#include "kernel.h"
#include <windows.h>
#include <shlwapi.h>
#pragma comment(lib, "shlwapi.lib")
#include <algorithm>
#include <atomic>
#include <map>
#include <mutex>
#include <unordered_map>
#include <vector>

static std::string lower(std::string s) { std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)tolower(c); }); return s; }

std::string data_root() {
    static const std::string r = [] {
        if (const char* e = getenv("ASURA_ROOT")) return std::string(e);
        if (const char* e = getenv("RECOMPLAUNCHER_DATA")) if (*e) {   // started by RecompLauncher: everything the player keeps goes in the folder it names
            std::string d = e; for (char& c : d) if (c == '/') c = '\\';
            while (d.size() > 3 && d.back() == '\\') d.pop_back();
            CreateDirectoryA(d.c_str(), nullptr);
            return d;
        }
        char p[MAX_PATH]; GetModuleFileNameA(nullptr, p, MAX_PATH);
        std::string d = p; d = d.substr(0, d.find_last_of('\\'));
        const std::string exeDir = d;
        for (int up = 0; up < 3; up++) {                         // the folder holding game\disc: next to the exe, or above it (host\build\asura.exe)
            if (GetFileAttributesA((d + "\\game\\disc").c_str()) != INVALID_FILE_ATTRIBUTES) return d;
            d = d.substr(0, d.find_last_of('\\'));
        }
        return exeDir;                                           // not set up yet: setup unpacks into the exe's folder
    }();
    return r;
}

struct Mount { std::string host; bool writable; };
static std::mutex g_fsLock;
static std::map<std::string, Mount> g_mounts;              // lower-case "name:" -> folder
static std::map<std::string, std::string> g_links;         // lower-case "name:" -> target device path

void content_mount(const std::string& root, const std::string& dir, bool writable) {
    std::lock_guard<std::mutex> g(g_fsLock);
    std::string k = lower(root);
    if (k.empty() || k.back() != ':') k += ':';
    g_mounts[k] = { dir, writable };
    LOG("[fs] mount %s -> %s%s\n", k.c_str(), dir.c_str(), writable ? "" : " (read only)");
}
void content_unmount(const std::string& root) {
    std::lock_guard<std::mutex> g(g_fsLock);
    std::string k = lower(root);
    if (k.empty() || k.back() != ':') k += ':';
    g_mounts.erase(k);
}

static bool strip_prefix(const std::string& low, const char* pre, size_t& n) { n = strlen(pre); return low.compare(0, n, pre) == 0; }

bool resolve_game_path(const std::string& inRaw, std::string& out, bool& writable) {
    std::string in = inRaw;
    std::replace(in.begin(), in.end(), '/', '\\');
    if (in.find("..\\") != std::string::npos) return false;
    std::string low = lower(in);
    size_t n;
    if (strip_prefix(low, "\\??\\", n)) { in = in.substr(n); low = low.substr(n); }
    std::lock_guard<std::mutex> g(g_fsLock);
    for (int depth = 0; depth < 4; depth++) {   // follow symbolic links
        size_t colon = low.find(':');
        if (colon == std::string::npos || colon > 32) break;
        auto it = g_links.find(low.substr(0, colon + 1));
        if (it == g_links.end()) break;
        in = it->second + in.substr(colon + 1); low = lower(in);
    }
    static const char* disc[] = { "game:\\", "d:\\", "\\device\\cdrom0\\", "game:", "d:", "\\device\\cdrom0" };
    for (const char* pre : disc) if (strip_prefix(low, pre, n)) {
        std::string rest = in.substr(n);
        while (!rest.empty() && rest[0] == '\\') rest.erase(0, 1);
        out = data_root() + "\\game\\disc" + (rest.empty() ? "" : "\\" + rest);
        writable = false;
        return true;
    }
    if (strip_prefix(low, "update:", n)) {   // title update content: this TU ships only the executable patch, so an empty folder
        std::string rest = in.substr(n);
        while (!rest.empty() && rest[0] == '\\') rest.erase(0, 1);
        out = data_root() + "\\game\\update" + (rest.empty() ? "" : "\\" + rest);
        writable = false;
        return true;
    }
    size_t colon = low.find(':');
    if (colon != std::string::npos) {
        auto it = g_mounts.find(low.substr(0, colon + 1));
        if (it != g_mounts.end()) {
            std::string rest = in.substr(colon + 1);
            while (!rest.empty() && rest[0] == '\\') rest.erase(0, 1);
            out = rest.empty() ? it->second.host : it->second.host + "\\" + rest;
            writable = it->second.writable;
            return true;
        }
    }
    return false;
}

// ObCreateSymbolicLink(ANSI_STRING* link, ANSI_STRING* target)
static void ObCreateSymbolicLink_(PPCContext& ctx, uint8_t*) {
    std::string link = lower(guest_ansi_string(ctx.r3.u32)), target = guest_ansi_string(ctx.r4.u32);
    if (link.compare(0, 4, "\\??\\") == 0) link = link.substr(4);
    if (link.empty() || link.back() != ':') link += ':';
    std::lock_guard<std::mutex> g(g_fsLock);
    g_links[link] = target;
    LOG("[fs] symbolic link %s -> %s\n", link.c_str(), target.c_str());
    ctx.r3.u64 = STATUS_SUCCESS;
}
static void ObDeleteSymbolicLink_(PPCContext& ctx, uint8_t*) {
    std::string link = lower(guest_ansi_string(ctx.r3.u32));
    if (link.compare(0, 4, "\\??\\") == 0) link = link.substr(4);
    std::lock_guard<std::mutex> g(g_fsLock);
    g_links.erase(link);
    ctx.r3.u64 = STATUS_SUCCESS;
}

// ---- open files ----
struct GuestFile {
    HANDLE h = INVALID_HANDLE_VALUE;
    std::string path;
    bool dir = false, writable = false;
    bool titleMovie = false;                                                // a title / main menu background movie (TitleMenu_Bg*.bik)
    std::vector<std::pair<uint64_t, uint8_t>> patches;                      // bytes replaced as they are read (60 fps mode: see coalesced_patches)
    uint64_t pos = 0;
    std::vector<WIN32_FIND_DATAA> entries; size_t next = 0; bool listed = false;
    std::mutex m;
};
static std::mutex g_filesLock;
static std::unordered_map<uint32_t, std::shared_ptr<GuestFile>> g_files;
static std::shared_ptr<GuestFile> file_of(uint32_t h) {
    std::lock_guard<std::mutex> g(g_filesLock);
    auto it = g_files.find(h);
    return it == g_files.end() ? nullptr : it->second;
}
// 60 and 24 fps modes (ASURA_FPS=60|24, ASURA_FPS60=1, or Frame Rate in Options): UE3 holds the game to the engine config's MaxSmoothedFrameRate, 30 in the
// console sections of Coalesced_*.bin (UTF-16 strings; the key, then its value as its own string). Every such value of "30" reads as "60" or "24".
// The file on disk is not changed.
static std::vector<std::pair<uint64_t, uint8_t>> coalesced_patches(HANDLE h) {
    std::vector<std::pair<uint64_t, uint8_t>> out;
    int settings_target_fps();                                              // options.cpp: ASURA_FPS (24, 30, 60) or ASURA_FPS60
    const int fps = settings_target_fps();
    if (fps == 30) return out;
    LARGE_INTEGER sz; if (!GetFileSizeEx(h, &sz) || sz.QuadPart <= 0 || sz.QuadPart > (64ll << 20)) return out;
    std::vector<uint8_t> d((size_t)sz.QuadPart);
    OVERLAPPED ov{}; DWORD n = 0;
    if (!ReadFile(h, d.data(), (DWORD)d.size(), &n, &ov) || n != d.size()) return out;
    const char* key = "MaxSmoothedFrameRate";
    const size_t kl = strlen(key);
    for (size_t i = 0; i + kl * 2 + 32 < d.size(); i++) {
        size_t k = 0;                                                       // the key as UTF-16, either byte order: its letters every other byte
        while (k < kl && d[i + k * 2] == (uint8_t)key[k]) k++;
        if (k != kl) continue;
        const size_t end = i + kl * 2;
        for (size_t j = end; j + 2 < end + 24 && j + 2 < d.size(); j++)     // the value's first two characters
            if (d[j] == '3' && (d[j + 2] == '0') && d[j + 1] == 0) {
                if (fps == 60) out.push_back({ j, (uint8_t)'6' });
                else { out.push_back({ j, (uint8_t)'2' }); out.push_back({ j + 2, (uint8_t)'4' }); }   // 24
                break;
            }
            else if (d[j] >= '0' && d[j] <= '9') break;                     // some other value (62 in the PC sections): leave it
        i = end;
    }
    return out;
}
// The title screen and main menu play TitleMenu_Bg*.bik behind them and keep it open while it plays: the Graphics Options menu (options.cpp) opens only then.
static std::atomic<int> g_titleMovies{0};
bool title_screen_active() { return g_titleMovies.load() > 0; }
void file_close(uint32_t h) {
    std::shared_ptr<GuestFile> f;
    { std::lock_guard<std::mutex> g(g_filesLock); auto it = g_files.find(h); if (it == g_files.end()) return; f = it->second; g_files.erase(it); }
    if (f->titleMovie) g_titleMovies--;
    if (f->h != INVALID_HANDLE_VALUE) CloseHandle(f->h);
}
static void set_iosb(uint32_t iosb, uint32_t status, uint32_t info) { if (iosb) { wr32(iosb, status); wr32(iosb + 4, info); } }
static uint64_t ft64(const FILETIME& f) { return ((uint64_t)f.dwHighDateTime << 32) | f.dwLowDateTime; }
static uint32_t status_of_error(DWORD e) {
    switch (e) {
      case ERROR_FILE_NOT_FOUND: return STATUS_OBJECT_NAME_NOT_FOUND;
      case ERROR_PATH_NOT_FOUND: return STATUS_OBJECT_PATH_NOT_FOUND;
      case ERROR_FILE_EXISTS: case ERROR_ALREADY_EXISTS: return STATUS_OBJECT_NAME_COLLISION;
      case ERROR_ACCESS_DENIED: return STATUS_ACCESS_DENIED;
      default: return STATUS_UNSUCCESSFUL;
    }
}
// the path named by OBJECT_ATTRIBUTES {u32 root_directory; ANSI_STRING* name; u32 attributes}
static std::string oa_path(uint32_t oa) {
    std::string name = guest_ansi_string(rd32(oa + 4));
    uint32_t root = rd32(oa);
    if (root) if (auto f = file_of(root)) return "@" + f->path + (name.empty() ? "" : "\\" + name);   // '@': already a host path
    return name;
}
static bool host_path_of(const std::string& p, std::string& out, bool& writable) {
    if (!p.empty() && p[0] == '@') { out = p.substr(1); writable = false; return true; }
    return resolve_game_path(p, out, writable);
}

// NtCreateFile(handle*, access, attributes*, iosb*, allocation*, file_attributes, share, disposition, options [stack])
// disposition: 0 supersede, 1 open, 2 create, 3 open_if, 4 overwrite, 5 overwrite_if
static void open_file(PPCContext& ctx, uint32_t outH, uint32_t access, uint32_t oa, uint32_t iosb, uint32_t disposition, uint32_t options) {
    std::string name = oa_path(oa), path; bool writable = false;
    // ASURA_SKIPINTRO: the start-up movies (autosave notice and the four logos) open as an empty file, for faster test runs
    // (a missing movie is a fatal I/O error in this game; an empty one is skipped)
    static const bool kSkipIntro = getenv("ASURA_SKIPINTRO") != nullptr;
    bool skipped = false;
    if (kSkipIntro) {
        const std::string low = lower(name);
        for (const char* m : { "00_autosave_xenon.bik", "40_capcomlogo.bik", "40_cc2logo.bik", "20_ue3logo.bik", "20_speedtreelogo.bik" })
            if (low.size() >= strlen(m) && low.compare(low.size() - strlen(m), std::string::npos, m) == 0) skipped = true;
    }
    // ASURA_SKIPMOVIES=name.bik,name.bik: more movies served as one frame the same way, for test runs (AW_S000_A000.bik is episode 1's
    // 18.2 s opening; replays\complete_ep1_short.txt is the episode 1 recording shifted to match)
    if (const char* list = getenv("ASURA_SKIPMOVIES")) {
        const std::string low = lower(name), l = lower(list);
        for (size_t p = 0; p < l.size();) {
            size_t e = l.find(',', p); if (e == std::string::npos) e = l.size();
            const std::string m = l.substr(p, e - p);
            if (!m.empty() && low.size() >= m.size() && low.compare(low.size() - m.size(), std::string::npos, m) == 0) skipped = true;
            p = e + 1;
        }
    }
    if (skipped) {   // serve cache\intro\<movie>: the original's header and first frame only (as tools\bink1frame.py makes them)
        std::string src; bool w = false;
        if (resolve_game_path(name, src, w)) {
            const std::string dir = data_root() + "\\cache\\intro", dst = dir + src.substr(src.find_last_of('\\'));
            if (GetFileAttributesA(dst.c_str()) == INVALID_FILE_ATTRIBUTES) {
                CreateDirectoryA((data_root() + "\\cache").c_str(), nullptr);
                CreateDirectoryA(dir.c_str(), nullptr);
                std::vector<uint8_t> d;
                if (FILE* f = fopen(src.c_str(), "rb")) { fseek(f, 0, SEEK_END); d.resize(ftell(f)); fseek(f, 0, SEEK_SET); fread(d.data(), 1, d.size(), f); fclose(f); }
                auto u32 = [&](size_t o) { uint32_t v; memcpy(&v, &d[o], 4); return v; };
                if (d.size() > 64 && !memcmp(d.data(), "BIK", 3)) {
                    const size_t table = 44 + u32(40) * 12;
                    const uint32_t off0 = u32(table), off1 = u32(table + 4), n = (off1 & ~1u) - (off0 & ~1u);
                    std::vector<uint8_t> o(d.begin(), d.begin() + table);
                    const uint32_t nt = (uint32_t)table + 8, one = 1, total = nt + n;
                    memcpy(&o[8], &one, 4); memcpy(&o[12], &n, 4); memcpy(&o[16], &one, 4);
                    const uint32_t t0 = nt | (off0 & 1), t1 = total, sz = total - 8;
                    o.insert(o.end(), (const uint8_t*)&t0, (const uint8_t*)&t0 + 4);
                    o.insert(o.end(), (const uint8_t*)&t1, (const uint8_t*)&t1 + 4);
                    o.insert(o.end(), d.begin() + (off0 & ~1u), d.begin() + (off0 & ~1u) + n);
                    memcpy(&o[4], &sz, 4);
                    if (FILE* f = fopen(dst.c_str(), "wb")) { fwrite(o.data(), 1, o.size(), f); fclose(f); }
                }
            }
            if (GetFileAttributesA(dst.c_str()) != INVALID_FILE_ATTRIBUTES) {
                LOG("[file] '%s' replaced by its first frame (ASURA_SKIPINTRO)\n", name.c_str());
                name = "@" + dst;
            }
        }
    }
    if (!host_path_of(name, path, writable)) {
        LOG("[file] '%s' -> not mapped\n", name.c_str());
        set_iosb(iosb, STATUS_OBJECT_PATH_NOT_FOUND, 0); ctx.r3.u64 = STATUS_OBJECT_PATH_NOT_FOUND; return;
    }
    DWORD attr = GetFileAttributesA(path.c_str());
    const bool existed = attr != INVALID_FILE_ATTRIBUTES;
    bool isDir = (options & 1) || (existed && (attr & FILE_ATTRIBUTE_DIRECTORY));
    const bool wantsWrite = disposition != 1 || (access & 0x40000006);   // GENERIC_WRITE | FILE_WRITE_DATA | FILE_APPEND_DATA
    if (!writable && (disposition == 0 || disposition == 2 || disposition == 4 || disposition == 5 || (disposition == 3 && !existed))) {
        uint32_t st = existed ? STATUS_ACCESS_DENIED : STATUS_OBJECT_NAME_NOT_FOUND;
        LOG("[file] '%s' disposition=%u on read-only storage -> %08X\n", name.c_str(), disposition, st);
        set_iosb(iosb, st, 0); ctx.r3.u64 = st; return;
    }
    if (isDir && !existed && writable && disposition != 1) CreateDirectoryA(path.c_str(), nullptr);
    static const DWORD kMode[6] = { CREATE_ALWAYS, OPEN_EXISTING, CREATE_NEW, OPEN_ALWAYS, TRUNCATE_EXISTING, OPEN_ALWAYS };
    DWORD mode = isDir ? OPEN_EXISTING : (disposition < 6 ? kMode[disposition] : OPEN_EXISTING);
    DWORD acc = GENERIC_READ | ((writable && wantsWrite && !isDir) ? GENERIC_WRITE : 0);
    HANDLE h = CreateFileA(path.c_str(), acc, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, mode, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        uint32_t st = status_of_error(GetLastError());
        LOG("[file] '%s' -> %08X\n", name.c_str(), st);
        set_iosb(iosb, st, 0); ctx.r3.u64 = st; return;
    }
    if (disposition == 5 && existed && !isDir) SetEndOfFile(h);   // overwrite_if
    auto f = std::make_shared<GuestFile>();
    f->h = h; f->path = path; f->dir = isDir; f->writable = writable;
    if (!isDir && StrStrIA(path.c_str(), "TitleMenu_Bg")) { f->titleMovie = true; g_titleMovies++; }
    if (!isDir && StrStrIA(path.c_str(), "Coalesced_")) {
        f->patches = coalesced_patches(h);
        if (!f->patches.empty()) LOG("[fps] %s: %zu MaxSmoothedFrameRate values of 30 read as %d\n", name.c_str(), f->patches.size(), [] { int settings_target_fps(); return settings_target_fps(); }());
    }
    uint32_t gh = handle_create(ob_create(0, 1, 0x10));
    { std::lock_guard<std::mutex> g(g_filesLock); g_files[gh] = f; }
    wr32(outH, gh);
    uint32_t info = !existed ? 2 : (disposition == 0 ? 0 : (disposition >= 4 ? 3 : 1));   // created / superseded / overwritten / opened
    set_iosb(iosb, STATUS_SUCCESS, info);
    LOG("[file] open '%s'%s -> %08X\n", name.c_str(), isDir ? " (dir)" : "", gh);
    {   // the episode's map, from its cooked packages (BC-S250_... is episode 22): current_map() for rules that differ by episode
        const size_t p = name.find("\\BC-S");
        if (p != std::string::npos && name.size() >= p + 8) { void set_current_map(const char*); set_current_map(name.substr(p + 1, 7).c_str()); }
    }
    {   // ASURA_SHOTAFTERFILE="<file name text>:<from>-<to>" (xenos.cpp): note the frame that file is first opened
        static const std::string kAf = [] { const char* e = getenv("ASURA_SHOTAFTERFILE"); std::string v = e ? e : ""; const size_t c = v.rfind(':'); return c == std::string::npos ? v : v.substr(0, c); }();
        extern std::atomic<int64_t> g_shotFileFrame; uint64_t xma_log_frame();
        if (!kAf.empty() && g_shotFileFrame.load() < 0 && name.find(kAf) != std::string::npos) {
            g_shotFileFrame = (int64_t)xma_log_frame();
            LOG("[shot] %s opened at frame %llu: capturing relative to it\n", name.c_str(), (unsigned long long)xma_log_frame());
        }
        void shotfiles_note_open(const std::string& name); shotfiles_note_open(name);   // ASURA_SHOTFILES (xenos.cpp)
    }
    ctx.r3.u64 = STATUS_SUCCESS;
}
static void NtCreateFile_(PPCContext& ctx, uint8_t*) {
    open_file(ctx, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r10.u32, rd32(ctx.r1.u32 + 0x54));
}
// NtOpenFile(handle*, access, attributes*, iosb*, share, options)
static void NtOpenFile_(PPCContext& ctx, uint8_t*) {
    open_file(ctx, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, 1, ctx.r8.u32);
}

// The game's file reads, for the renderer's [hitch] lines (xenos.cpp): count, bytes and time since the last io_frame_stats call, and the last level
// package read (BC-S..., the scene being streamed).
static std::atomic<uint64_t> g_ioReads{0}, g_ioBytes{0}, g_ioTicks{0};
static std::mutex g_ioLevelLock;
static std::string g_ioLevel;
void io_frame_stats(uint64_t& reads, uint64_t& bytes, double& ms, std::string& level) {
    static LARGE_INTEGER freq{}; if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    reads = g_ioReads.exchange(0); bytes = g_ioBytes.exchange(0); ms = (double)g_ioTicks.exchange(0) * 1000.0 / (double)freq.QuadPart;
    std::lock_guard<std::mutex> g(g_ioLevelLock); level = g_ioLevel;
}
static uint32_t read_at(GuestFile& f, uint8_t* dst, uint32_t len, uint32_t offP, uint32_t& got) {
    std::lock_guard<std::mutex> g(f.m);
    uint64_t off = f.pos;
    if (offP) { uint64_t o = rd64(offP); if (o != 0xFFFFFFFFFFFFFFFEull && o != 0xFFFFFFFFFFFFFFFFull) off = o; }
    OVERLAPPED ov{}; ov.Offset = (DWORD)off; ov.OffsetHigh = (DWORD)(off >> 32);
    DWORD n = 0;
    LARGE_INTEGER t0, t1; QueryPerformanceCounter(&t0);
    BOOL ok = ReadFile(f.h, dst, len, &n, &ov);
    QueryPerformanceCounter(&t1);
    g_ioReads++; g_ioBytes += n; g_ioTicks += (uint64_t)(t1.QuadPart - t0.QuadPart);
    if (const size_t k = f.path.rfind("\\BC-S"); k != std::string::npos) {
        std::lock_guard<std::mutex> lg(g_ioLevelLock);
        if (g_ioLevel.compare(0, std::string::npos, f.path, k + 1, std::string::npos) != 0) g_ioLevel = f.path.substr(k + 1);
    }
    if (!ok && GetLastError() != ERROR_HANDLE_EOF) { got = 0; return STATUS_UNSUCCESSFUL; }
    for (const auto& p : f.patches) if (p.first >= off && p.first < off + n) dst[p.first - off] = p.second;
    f.pos = off + n; got = n;
    return (n == 0 && len) ? STATUS_END_OF_FILE : STATUS_SUCCESS;
}
static uint32_t write_at(GuestFile& f, const uint8_t* src, uint32_t len, uint32_t offP, uint32_t& put) {
    if (!f.writable) { put = 0; return STATUS_ACCESS_DENIED; }
    std::lock_guard<std::mutex> g(f.m);
    uint64_t off = f.pos;
    if (offP) { uint64_t o = rd64(offP); if (o == 0xFFFFFFFFFFFFFFFFull) { LARGE_INTEGER s; GetFileSizeEx(f.h, &s); off = s.QuadPart; } else if (o != 0xFFFFFFFFFFFFFFFEull) off = o; }
    OVERLAPPED ov{}; ov.Offset = (DWORD)off; ov.OffsetHigh = (DWORD)(off >> 32);
    DWORD n = 0;
    BOOL ok = WriteFile(f.h, src, len, &n, &ov);
    f.pos = off + n; put = n;
    return ok ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
}
// After a synchronous read or write: the event and the APC the caller asked for.
static void io_done(PPCContext&, uint32_t event, uint32_t apc, uint32_t apcCtx, uint32_t iosb) {
    if (event) event_set_by_handle(event);
    if (apc) apc_queue(apc, apcCtx, iosb, 0);   // PIO_APC_ROUTINE(context, iosb, reserved), at the thread's next alertable wait
}
// NtReadFile(handle, event, apc, apc_ctx, iosb, buffer, length, offset*)
static void NtReadFile_(PPCContext& ctx, uint8_t*) {
    auto f = file_of(ctx.r3.u32);
    uint32_t ev = ctx.r4.u32, apc = ctx.r5.u32, apcCtx = ctx.r6.u32, iosb = ctx.r7.u32, buf = ctx.r8.u32, len = ctx.r9.u32, offP = ctx.r10.u32;
    if (!f) { ctx.r3.u64 = STATUS_INVALID_HANDLE; return; }
    uint32_t got, st = read_at(*f, g_base + buf, len, offP, got);
    set_iosb(iosb, st, got);
    LOG("[file] read %s len=%X -> %X st=%08X\n", f->path.c_str() + data_root().size(), len, got, st);
    io_done(ctx, ev, apc, apcCtx, iosb);
    ctx.r3.u64 = st;
}
// FILE_SEGMENT_ELEMENT: an 8-byte union holding a 32-bit page pointer; take whichever half is set (logged once to settle it)
static uint32_t seg_page(uint32_t seg, uint32_t i) {
    uint32_t hi = rd32(seg + i * 8), lo = rd32(seg + i * 8 + 4);
    static bool once = false;
    if (!once) { once = true; LOG("[file] scatter/gather segment words %08X %08X\n", hi, lo); }
    return hi ? hi : lo;
}
// NtReadFileScatter(handle, event, apc, apc_ctx, iosb, segments*, length, offset*): segments are 4K page addresses
static void NtReadFileScatter_(PPCContext& ctx, uint8_t*) {
    auto f = file_of(ctx.r3.u32);
    uint32_t ev = ctx.r4.u32, apc = ctx.r5.u32, apcCtx = ctx.r6.u32, iosb = ctx.r7.u32, seg = ctx.r8.u32, len = ctx.r9.u32, offP = ctx.r10.u32;
    if (!f) { ctx.r3.u64 = STATUS_INVALID_HANDLE; return; }
    std::vector<uint8_t> tmp(len);
    uint32_t got, st = read_at(*f, tmp.data(), len, offP, got);
    for (uint32_t o = 0, i = 0; o < got; o += 0x1000, i++) memcpy(g_base + seg_page(seg, i), tmp.data() + o, std::min<uint32_t>(0x1000, got - o));
    set_iosb(iosb, st, got);
    io_done(ctx, ev, apc, apcCtx, iosb);
    ctx.r3.u64 = st;
}
static void NtWriteFile_(PPCContext& ctx, uint8_t*) {
    auto f = file_of(ctx.r3.u32);
    uint32_t ev = ctx.r4.u32, apc = ctx.r5.u32, apcCtx = ctx.r6.u32, iosb = ctx.r7.u32, buf = ctx.r8.u32, len = ctx.r9.u32, offP = ctx.r10.u32;
    if (!f) { ctx.r3.u64 = STATUS_INVALID_HANDLE; return; }
    uint32_t put, st = write_at(*f, g_base + buf, len, offP, put);
    set_iosb(iosb, st, put);
    io_done(ctx, ev, apc, apcCtx, iosb);
    ctx.r3.u64 = st;
}
static void NtWriteFileGather_(PPCContext& ctx, uint8_t*) {
    auto f = file_of(ctx.r3.u32);
    uint32_t ev = ctx.r4.u32, apc = ctx.r5.u32, apcCtx = ctx.r6.u32, iosb = ctx.r7.u32, seg = ctx.r8.u32, len = ctx.r9.u32, offP = ctx.r10.u32;
    if (!f) { ctx.r3.u64 = STATUS_INVALID_HANDLE; return; }
    std::vector<uint8_t> tmp(len);
    for (uint32_t o = 0, i = 0; o < len; o += 0x1000, i++) memcpy(tmp.data() + o, g_base + seg_page(seg, i), std::min<uint32_t>(0x1000, len - o));
    uint32_t put, st = write_at(*f, tmp.data(), len, offP, put);
    set_iosb(iosb, st, put);
    io_done(ctx, ev, apc, apcCtx, iosb);
    ctx.r3.u64 = st;
}
static void NtFlushBuffersFile_(PPCContext& ctx, uint8_t*) {
    auto f = file_of(ctx.r3.u32);
    if (f && f->writable) FlushFileBuffers(f->h);
    set_iosb(ctx.r4.u32, STATUS_SUCCESS, 0);
    ctx.r3.u64 = f ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}
// FILE_NETWORK_OPEN_INFORMATION (0x38): times, allocation, size, attributes
static void write_network_info(uint32_t o, const WIN32_FILE_ATTRIBUTE_DATA& a) {
    uint64_t size = ((uint64_t)a.nFileSizeHigh << 32) | a.nFileSizeLow;
    wr64(o + 0x00, ft64(a.ftCreationTime)); wr64(o + 0x08, ft64(a.ftLastAccessTime));
    wr64(o + 0x10, ft64(a.ftLastWriteTime)); wr64(o + 0x18, ft64(a.ftLastWriteTime));
    wr64(o + 0x20, (size + 0xFFF) & ~0xFFFull); wr64(o + 0x28, size);
    wr32(o + 0x30, a.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_READONLY) ? a.dwFileAttributes & 0x31 : 0x80);
    wr32(o + 0x34, 0);
}
// NtQueryFullAttributesFile(attributes*, FILE_NETWORK_OPEN_INFORMATION*)
static void NtQueryFullAttributesFile_(PPCContext& ctx, uint8_t*) {
    std::string name = oa_path(ctx.r3.u32), path; bool w;
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!host_path_of(name, path, w) || !GetFileAttributesExA(path.c_str(), GetFileExInfoStandard, &a)) {
        LOG("[file] attributes '%s' -> not found\n", name.c_str());
        ctx.r3.u64 = STATUS_OBJECT_NAME_NOT_FOUND; return;
    }
    write_network_info(ctx.r4.u32, a);
    ctx.r3.u64 = STATUS_SUCCESS;
}
// NtQueryInformationFile(handle, iosb, info*, length, class)
static void NtQueryInformationFile_(PPCContext& ctx, uint8_t*) {
    auto f = file_of(ctx.r3.u32);
    uint32_t iosb = ctx.r4.u32, info = ctx.r5.u32, cls = ctx.r7.u32;
    if (!f) { ctx.r3.u64 = STATUS_INVALID_HANDLE; return; }
    WIN32_FILE_ATTRIBUTE_DATA a{}; GetFileAttributesExA(f->path.c_str(), GetFileExInfoStandard, &a);
    uint64_t size = ((uint64_t)a.nFileSizeHigh << 32) | a.nFileSizeLow;
    uint32_t n = 0;
    switch (cls) {
      case 4:   // FileBasicInformation
        wr64(info, ft64(a.ftCreationTime)); wr64(info + 8, ft64(a.ftLastAccessTime)); wr64(info + 16, ft64(a.ftLastWriteTime));
        wr64(info + 24, ft64(a.ftLastWriteTime)); wr32(info + 32, f->dir ? 0x10 : 0x80); wr32(info + 36, 0); n = 40; break;
      case 5:   // FileStandardInformation
        wr64(info, (size + 0xFFF) & ~0xFFFull); wr64(info + 8, size); wr32(info + 16, 1); g_base[info + 20] = 0; g_base[info + 21] = f->dir; n = 24; break;
      case 14:  // FilePositionInformation
        wr64(info, f->pos); n = 8; break;
      case 34:  // FileNetworkOpenInformation
        write_network_info(info, a); n = 0x38; break;
      case 22:  // FileModeInformation
        wr32(info, 0); n = 4; break;
      case 26: {  // Xbox FileSectorInformation: the file's first disc sector (UE3 orders its reads by it). A stable per-path number will do.
        uint32_t h = 2166136261u; for (char c : f->path) h = (h ^ (uint8_t)tolower(c)) * 16777619u;
        wr32(info, (h >> 8) & 0x3FFFFF); wr32(info + 4, 0); n = 8; break; }
      case 35:  // FileAttributeTagInformation
        wr32(info, f->dir ? 0x10 : 0x80); wr32(info + 4, 0); n = 8; break;
      default:
        fprintf(stderr, "[file] NtQueryInformationFile class %u unsupported\n", cls);
        ctx.r3.u64 = STATUS_INVALID_INFO_CLASS; return;
    }
    set_iosb(iosb, STATUS_SUCCESS, n);
    ctx.r3.u64 = STATUS_SUCCESS;
}
static void NtSetInformationFile_(PPCContext& ctx, uint8_t*) {
    auto f = file_of(ctx.r3.u32);
    uint32_t iosb = ctx.r4.u32, info = ctx.r5.u32, cls = ctx.r7.u32;
    if (!f) { ctx.r3.u64 = STATUS_INVALID_HANDLE; return; }
    uint32_t st = STATUS_SUCCESS;
    switch (cls) {
      case 14: { std::lock_guard<std::mutex> g(f->m); f->pos = rd64(info); break; }
      case 19: case 20: {
        if (!f->writable) { st = STATUS_ACCESS_DENIED; break; }
        LARGE_INTEGER li; li.QuadPart = (LONGLONG)rd64(info);
        FILE_END_OF_FILE_INFO e{ li };
        if (!SetFileInformationByHandle(f->h, FileEndOfFileInfo, &e, sizeof e)) st = STATUS_UNSUCCESSFUL;
        break; }
      case 4: break;   // basic information (times): ignored
      case 13:         // disposition: delete on close
        if (!f->writable) st = STATUS_ACCESS_DENIED;
        else { FILE_DISPOSITION_INFO d{ g_base[info] != 0 }; SetFileInformationByHandle(f->h, FileDispositionInfo, &d, sizeof d); }
        break;
      default:
        fprintf(stderr, "[file] NtSetInformationFile class %u unsupported\n", cls);
        st = STATUS_INVALID_INFO_CLASS;
    }
    set_iosb(iosb, st, 0);
    ctx.r3.u64 = st;
}
// NtQueryVolumeInformationFile(handle, iosb, info*, length, class)
static void NtQueryVolumeInformationFile_(PPCContext& ctx, uint8_t*) {
    auto f = file_of(ctx.r3.u32);
    uint32_t iosb = ctx.r4.u32, info = ctx.r5.u32, len = ctx.r6.u32, cls = ctx.r7.u32;
    if (!f) { ctx.r3.u64 = STATUS_INVALID_HANDLE; return; }
    uint32_t n = 0;
    if (cls == 1) {        // FileFsVolumeInformation: creation time, serial, label length, supports objects, label
        memset(g_base + info, 0, std::min<uint32_t>(len, 0x18));
        wr32(info + 8, 0x12345678); n = 0x12;
    } else if (cls == 3) { // FileFsSizeInformation: total units, available units, sectors per unit, bytes per sector
        wr64(info, 0x100000); wr64(info + 8, f->writable ? 0x80000 : 0); wr32(info + 16, 8); wr32(info + 20, 0x200); n = 24;
    } else if (cls == 5) { // FileFsAttributeInformation: attributes, max name length, name length, name
        const char* fs = f->writable ? "FATX" : "GDFX";
        wr32(info, 0); wr32(info + 4, 255); wr32(info + 8, 4); memcpy(g_base + info + 12, fs, 4); n = 16;
    } else {
        fprintf(stderr, "[file] NtQueryVolumeInformationFile class %u unsupported\n", cls);
        ctx.r3.u64 = STATUS_INVALID_INFO_CLASS; return;
    }
    set_iosb(iosb, STATUS_SUCCESS, n);
    ctx.r3.u64 = STATUS_SUCCESS;
}
// NtQueryDirectoryFile(handle, event, apc, apc_ctx, iosb, info*, length, mask*, restart [stack]): FILE_DIRECTORY_INFORMATION, one entry per call
static void NtQueryDirectoryFile_(PPCContext& ctx, uint8_t*) {
    auto f = file_of(ctx.r3.u32);
    uint32_t iosb = ctx.r7.u32, info = ctx.r8.u32, len = ctx.r9.u32, maskP = ctx.r10.u32;
    bool restart = rd32(ctx.r1.u32 + 0x54) != 0;
    if (!f) { ctx.r3.u64 = STATUS_INVALID_HANDLE; return; }
    std::lock_guard<std::mutex> g(f->m);
    if (!f->listed || restart) {
        f->entries.clear(); f->next = 0; f->listed = true;
        std::string mask = maskP ? guest_ansi_string(maskP) : "";
        if (mask.empty()) mask = "*";
        WIN32_FIND_DATAA fd;
        HANDLE fh = FindFirstFileA((f->path + "\\" + mask).c_str(), &fd);
        if (fh != INVALID_HANDLE_VALUE) {
            do { if (strcmp(fd.cFileName, ".") && strcmp(fd.cFileName, "..")) f->entries.push_back(fd); } while (FindNextFileA(fh, &fd));
            FindClose(fh);
        }
    }
    if (f->next >= f->entries.size()) {
        uint32_t st = f->next == 0 ? STATUS_NO_SUCH_FILE : STATUS_NO_MORE_FILES;
        set_iosb(iosb, st, 0); ctx.r3.u64 = st; return;
    }
    const WIN32_FIND_DATAA& fd = f->entries[f->next];
    uint32_t nl = (uint32_t)strlen(fd.cFileName);
    if (len < 0x40 + nl) { set_iosb(iosb, STATUS_BUFFER_OVERFLOW, 0); ctx.r3.u64 = STATUS_BUFFER_OVERFLOW; return; }
    uint64_t size = ((uint64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
    wr32(info, 0); wr32(info + 4, (uint32_t)f->next);
    wr64(info + 0x08, ft64(fd.ftCreationTime)); wr64(info + 0x10, ft64(fd.ftLastAccessTime));
    wr64(info + 0x18, ft64(fd.ftLastWriteTime)); wr64(info + 0x20, ft64(fd.ftLastWriteTime));
    wr64(info + 0x28, size); wr64(info + 0x30, (size + 0xFFF) & ~0xFFFull);
    wr32(info + 0x38, (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? 0x10 : 0x80);
    wr32(info + 0x3C, nl);
    memcpy(g_base + info + 0x40, fd.cFileName, nl);
    f->next++;
    set_iosb(iosb, STATUS_SUCCESS, 0x40 + nl);
    ctx.r3.u64 = STATUS_SUCCESS;
}
static void NtDeviceIoControlFile_(PPCContext& ctx, uint8_t*) {
    LOG("[file] NtDeviceIoControlFile handle=%08X code=%08X lr=%08X\n", ctx.r3.u32, ctx.r8.u32, (uint32_t)ctx.lr);
    ctx.r3.u64 = STATUS_NOT_IMPLEMENTED;
}

void register_file_imports() {
    register_import("NtCreateFile", NtCreateFile_);
    register_import("NtOpenFile", NtOpenFile_);
    register_import("NtReadFile", NtReadFile_);
    register_import("NtReadFileScatter", NtReadFileScatter_);
    register_import("NtWriteFile", NtWriteFile_);
    register_import("NtWriteFileGather", NtWriteFileGather_);
    register_import("NtFlushBuffersFile", NtFlushBuffersFile_);
    register_import("NtQueryFullAttributesFile", NtQueryFullAttributesFile_);
    register_import("NtQueryInformationFile", NtQueryInformationFile_);
    register_import("NtSetInformationFile", NtSetInformationFile_);
    register_import("NtQueryVolumeInformationFile", NtQueryVolumeInformationFile_);
    register_import("NtQueryDirectoryFile", NtQueryDirectoryFile_);
    register_import("NtDeviceIoControlFile", NtDeviceIoControlFile_);
    register_import("ObCreateSymbolicLink", ObCreateSymbolicLink_);
    register_import("ObDeleteSymbolicLink", ObDeleteSymbolicLink_);
}
