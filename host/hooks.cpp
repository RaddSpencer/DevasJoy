// Overrides of recompiled game functions (XenonRecomp emits them as weak symbols; __imp__ is the original).
#include "kernel.h"
#include <windows.h>
#include <cmath>
#include <atomic>
#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <mutex>

static std::string guest_wide(uint32_t p, size_t max = 2048) {
    std::string s;
    for (size_t i = 0; p && i < max; i++) { uint16_t c = rd16(p + (uint32_t)i * 2); if (!c) break; s += c < 0x80 ? (char)c : '?'; }
    return s;
}
static std::string guest_text(uint32_t p) {   // ASCII or UTF-16, whichever the bytes look like
    if (!p || IsBadReadPtr(g_base + p, 4)) return "(null)";
    return (g_base[p] == 0 && g_base[p + 1] != 0) ? guest_wide(p) : guest_cstr(p, 2048);
}

// Write watch for one guest word (ASURA_CULLWATCH=<entry index>, armed by the cull dump below at its first frame): its page is
// made read-only; each write to the word logs the host code address (look it up in asura.map), the guest lr and the values.
extern thread_local PPCContext* g_ctx;
// Watches a whole table of 156-byte entries [g_watchLo, g_watchHi): logs every write that turns an entry's word at
uint64_t gpu_frame_number();
// g_watchField from nonzero to zero (the code address, the guest lr, the entry index). Other writes are stepped silently.
static uint32_t g_watchLo = 0, g_watchHi = 0, g_watchField = 56;
static thread_local bool t_watchStep = false;
static thread_local uint32_t t_watchWord = 0, t_watchOld = 0;
static thread_local uintptr_t t_watchRip = 0;
static void watch_protect(DWORD prot) {
    DWORD old; const uint32_t lo = g_watchLo & ~0xFFFu, hi = (g_watchHi + 0xFFFu) & ~0xFFFu;
    VirtualProtect(g_base + lo, hi - lo, prot, &old);
}
static LONG CALLBACK watch_handler(PEXCEPTION_POINTERS ep) {
    const DWORD code = ep->ExceptionRecord->ExceptionCode;
    if (!g_watchHi) return EXCEPTION_CONTINUE_SEARCH;
    const uint32_t lo = g_watchLo & ~0xFFFu, hi = (g_watchHi + 0xFFFu) & ~0xFFFu;
    if (code == EXCEPTION_ACCESS_VIOLATION && ep->ExceptionRecord->NumberParameters >= 2 && ep->ExceptionRecord->ExceptionInformation[0] == 1 && !t_watchStep) {
        uint8_t* a = (uint8_t*)ep->ExceptionRecord->ExceptionInformation[1];
        if (a >= g_base + lo && a < g_base + hi) {
            const uint32_t ga = (uint32_t)(a - g_base);
            t_watchWord = 0;
            if (ga >= g_watchLo && ga < g_watchHi) {
                const uint32_t w = ga - ((ga - g_watchLo) % 156) + g_watchField;   // the watched word of this entry
                if (ga + 4 > w && ga < w + 4) { t_watchWord = w; t_watchOld = rd32(w); t_watchRip = ep->ContextRecord->Rip; }
            }
            watch_protect(PAGE_READWRITE);
            ep->ContextRecord->EFlags |= 0x100;
            t_watchStep = true;
            return EXCEPTION_CONTINUE_EXECUTION;
        }
    }
    if (code == EXCEPTION_SINGLE_STEP && t_watchStep) {
        t_watchStep = false;
        if (t_watchWord && !t_watchOld && rd32(t_watchWord)) {                // set (it is cleared every frame; whoever sets it decides)
            static const uintptr_t mod = (uintptr_t)GetModuleHandleA(nullptr);
            fprintf(stderr, "[watch] f=%llu entry %u word %08X: 0 -> %08X at host +%llX, guest lr=%08X\n", (unsigned long long)gpu_frame_number(),
                    (t_watchWord - g_watchLo) / 156, t_watchWord, rd32(t_watchWord), (unsigned long long)(t_watchRip - mod), g_ctx ? (uint32_t)g_ctx->lr : 0);
        }
        watch_protect(PAGE_READONLY);
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    return EXCEPTION_CONTINUE_SEARCH;
}
static void watch_arm(uint32_t lo, uint32_t hi, uint32_t field) {
    if (g_watchHi) return;
    AddVectoredExceptionHandler(1, watch_handler);
    g_watchLo = lo; g_watchHi = hi; g_watchField = field;
    watch_protect(PAGE_READONLY);
    fprintf(stderr, "[watch] watching %08X-%08X, word +%u of each 156-byte entry\n", lo, hi, field);
}

// ASURA_PHYSWATCH=<physical hex>: write-protect that physical page in all three windows (A0, C0, E0 views of the same memory) from
// the first frame, and log the first writes: which window and address, the host code address and the guest lr.
static uint32_t g_pwPhys = 0;
static thread_local int t_pwStep = 0;
static void pw_protect(DWORD prot) {
    DWORD old;
    for (uint32_t w : { 0xA0000000u, 0xC0000000u, 0xE0000000u }) VirtualProtect(g_base + w + g_pwPhys, 0x1000, prot, &old);
}
static LONG CALLBACK pw_handler(PEXCEPTION_POINTERS ep) {
    const DWORD code = ep->ExceptionRecord->ExceptionCode;
    if (!g_pwPhys) return EXCEPTION_CONTINUE_SEARCH;
    if (code == EXCEPTION_ACCESS_VIOLATION && ep->ExceptionRecord->NumberParameters >= 2 && ep->ExceptionRecord->ExceptionInformation[0] == 1 && !t_pwStep) {
        const uint8_t* a = (const uint8_t*)ep->ExceptionRecord->ExceptionInformation[1];
        for (uint32_t w : { 0xA0000000u, 0xC0000000u, 0xE0000000u }) {
            if (a >= g_base + w + g_pwPhys && a < g_base + w + g_pwPhys + 0x1000) {
                static int n = 0;
                static const uintptr_t mod = (uintptr_t)GetModuleHandleA(nullptr);
                if (n++ < 40) fprintf(stderr, "[physwatch] f=%llu write to %08X (window %08X) at host +%llX, guest lr=%08X\n", (unsigned long long)gpu_frame_number(),
                                      (uint32_t)(a - g_base), w, (unsigned long long)(ep->ContextRecord->Rip - mod), g_ctx ? (uint32_t)g_ctx->lr : 0);
                pw_protect(PAGE_READWRITE);
                ep->ContextRecord->EFlags |= 0x100;
                t_pwStep = 1;
                return EXCEPTION_CONTINUE_EXECUTION;
            }
        }
    }
    if (code == EXCEPTION_SINGLE_STEP && t_pwStep) { t_pwStep = 0; pw_protect(PAGE_READONLY); return EXCEPTION_CONTINUE_EXECUTION; }
    return EXCEPTION_CONTINUE_SEARCH;
}
void physwatch_tick() {
    static bool armed = false;
    if (armed) return;
    armed = true;
    if (const char* e = getenv("ASURA_PHYSWATCH")) {
        g_pwPhys = (uint32_t)strtoul(e, nullptr, 16) & ~0xFFFu;
        AddVectoredExceptionHandler(1, pw_handler);
        pw_protect(PAGE_READONLY);
        fprintf(stderr, "[physwatch] watching physical %08X in A0, C0 and E0\n", g_pwPhys);
    }
}

// ASURA_DISTDUMP="first,last" (frames): sub_8273D208 is UE3's per-object, per-view distance cull. With r29 = the object's
// scene info and r31 = the view: squared distance from the view origin (+880) to the bounds box (+16 origin, +28 extent);
// culled when beyond min(+48 * c * c, view +208), c the float at 832AC300, or nearer than +44, or the +60 test. Logs the inputs.
static float rdf(uint32_t a) { uint32_t w = rd32(a); float f; memcpy(&f, &w, 4); return f; }
std::string ue_component_template(uint32_t comp);                           // uescript.cpp
static thread_local uint32_t t_distPrim = 0;
static bool dist_only(const char* only, const std::string& name) {         // ASURA_DISTONLY: texts separated by '|'
    if (name.empty()) return false;
    for (const char* p = only; *p;) {
        const char* e = strchr(p, '|'); const std::string t(p, e ? e - p : strlen(p));
        if (!t.empty() && name.find(t) != std::string::npos) return true;
        if (!e) break; p = e + 1;
    }
    return false;
}
PPC_FUNC_IMPL(__imp__sub_8273D208);
PPC_FUNC(sub_8273D208) {
    static long long first = -2, last = -2;
    static bool rel = false;                                                // "+first,last": frames after ASURA_SHOTAFTERFILE's file opens
    if (first == -2) { first = last = -1; if (const char* e = getenv("ASURA_DISTDUMP")) { rel = e[0] == '+'; sscanf(e + rel, "%lld,%lld", &first, &last); } }
    extern std::atomic<int64_t> g_shotFileFrame;
    const long long f = (long long)gpu_frame_number() - (rel ? (g_shotFileFrame.load() >= 0 ? g_shotFileFrame.load() : (1ll << 40)) : 0);
    static const char* kOnly = getenv("ASURA_DISTONLY");                   // only components whose particle template's name holds this text
    if (f >= first && f <= last && ctx.r4.u32 && (!kOnly || dist_only(kOnly, ue_component_template(rd32(rd32(ctx.r4.u32) + 8))))) {
        const uint32_t prim = ctx.r4.u32, self = ctx.r3.u32, view = rd32(self + 80);
        const float ox = rdf(prim + 16), oy = rdf(prim + 20), oz = rdf(prim + 24), ex = rdf(prim + 28), ey = rdf(prim + 32), ez = rdf(prim + 36);
        const float vx = rdf(view + 880), vy = rdf(view + 884), vz = rdf(view + 888);
        auto axis = [](float v, float o, float e) { return v < o - e ? o - e - v : (v > o + e ? v - o - e : 0.0f); };
        const float dx = axis(vx, ox, ex), dy = axis(vy, oy, ey), dz = axis(vz, oz, ez), d2 = dx * dx + dy * dy + dz * dz;
        fprintf(stderr, "[dist] %s f=%lld prim=%08X origin=%g,%g,%g extent=%g,%g,%g view=%g,%g,%g dist=%g min+44=%g max+48=%g +60=%g c=%g view+208=%g flags+76=%u r5=%u\n",
                kOnly ? ue_component_template(rd32(rd32(prim) + 8)).c_str() : "", f, prim, ox, oy, oz, ex, ey, ez, vx, vy, vz, sqrtf(d2), rdf(prim + 44), rdf(prim + 48), rdf(prim + 60), rdf(0x832AC300), rdf(self + 208), rd32(prim + 76), ctx.r5.u32);
        t_distPrim = prim;
        __imp__sub_8273D208(ctx, base);
        t_distPrim = 0;
        return;
    }
    __imp__sub_8273D208(ctx, base);
}
// ASURA_VIEWWATCH=<count>: the first time a view's flag word (+3912) has 0x08000000 ("ignore existing queries") without 0x04000000, watch that
// word: log <count> writes that change it (host code address, guest lr, old and new value), then stop.
static uint32_t g_vwWord = 0; static std::atomic<int> g_vwLeft{0};
static thread_local bool t_vwStep = false; static thread_local uint32_t t_vwOld = 0; static thread_local uintptr_t t_vwRip = 0; static thread_local bool t_vwHit = false;
static void vw_protect(DWORD prot) { DWORD old; VirtualProtect(g_base + (g_vwWord & ~0xFFFu), 0x1000, prot, &old); }
static LONG CALLBACK vw_handler(PEXCEPTION_POINTERS ep) {
    if (!g_vwWord) return EXCEPTION_CONTINUE_SEARCH;
    const DWORD code = ep->ExceptionRecord->ExceptionCode;
    if (code == EXCEPTION_ACCESS_VIOLATION && ep->ExceptionRecord->NumberParameters >= 2 && ep->ExceptionRecord->ExceptionInformation[0] == 1 && !t_vwStep) {
        uint8_t* a = (uint8_t*)ep->ExceptionRecord->ExceptionInformation[1];
        if (a >= g_base + (g_vwWord & ~0xFFFu) && a < g_base + (g_vwWord & ~0xFFFu) + 0x1000) {
            const uint32_t ga = (uint32_t)(a - g_base);
            t_vwHit = ga + 8 > g_vwWord && ga < g_vwWord + 4;
            t_vwOld = rd32(g_vwWord); t_vwRip = ep->ContextRecord->Rip;
            vw_protect(PAGE_READWRITE);
            ep->ContextRecord->EFlags |= 0x100; t_vwStep = true;
            return EXCEPTION_CONTINUE_EXECUTION;
        }
    }
    if (code == EXCEPTION_SINGLE_STEP && t_vwStep) {
        t_vwStep = false;
        if (t_vwHit && rd32(g_vwWord) != t_vwOld) {
            static const uintptr_t mod = (uintptr_t)GetModuleHandleA(nullptr);
            fprintf(stderr, "[viewwatch] f=%llu %08X: %08X -> %08X at host +%llX, guest lr=%08X\n", (unsigned long long)gpu_frame_number(), g_vwWord, t_vwOld, rd32(g_vwWord),
                    (unsigned long long)(t_vwRip - mod), g_ctx ? (uint32_t)g_ctx->lr : 0);
            if (--g_vwLeft <= 0) { vw_protect(PAGE_READWRITE); g_vwWord = 0; return EXCEPTION_CONTINUE_EXECUTION; }
        }
        vw_protect(PAGE_READONLY);
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    return EXCEPTION_CONTINUE_SEARCH;
}
static void view_watch(uint32_t view) {                                    // ASURA_VIEWWATCH=<writes per word>[,+<frames after ASURA_SHOTAFTERFILE's file>]
    static int kN = -1; static long long kFrom = 0; static bool kRel = false;
    if (kN < 0) { kN = 0; if (const char* e = getenv("ASURA_VIEWWATCH")) { kN = atoi(e); if (const char* c = strchr(e, ',')) { kRel = c[1] == '+'; kFrom = atoll(c + 1 + kRel); } } }
    if (!kN || (rd32(view + 3912) & 0x0C000000u) != 0x08000000u || g_vwWord == view + 3912) return;
    extern std::atomic<int64_t> g_shotFileFrame;
    const long long f = (long long)gpu_frame_number();
    if (kRel ? (g_shotFileFrame.load() < 0 || f < g_shotFileFrame.load() + kFrom) : f < kFrom) return;
    static std::mutex m; std::lock_guard<std::mutex> g(m);
    static int words = 0; static bool handler = false;
    if (words >= 8) return;
    if (g_vwWord) vw_protect(PAGE_READWRITE);
    if (!handler) { handler = true; AddVectoredExceptionHandler(1, vw_handler); }
    words++; g_vwLeft = kN; g_vwWord = view + 3912;
    fprintf(stderr, "[viewwatch] f=%llu view %08X flags %08X: watching (lr %08X)\n", (unsigned long long)f, view, rd32(view + 3912), g_ctx ? (uint32_t)g_ctx->lr : 0);
    vw_protect(PAGE_READONLY);
}
// ASURA_CAMCUTLOG=+<from>,<count> (frames after ASURA_SHOTAFTERFILE's file): UE3's large-camera-movement test (sub_8273D000: view, its view
// state's previous view matrix (+576) and origin (+640), f1 rotation threshold in degrees, f2 distance). True makes the view a camera cut:
// it ignores its occlusion queries, so nothing in it is "surely visible" and no LastRenderTime is stamped.
PPC_FUNC_IMPL(__imp__sub_8273D000);
PPC_FUNC(sub_8273D000) {
    static long long from = -1, count = 0;
    if (from < 0) { from = 1ll << 40; if (const char* e = getenv("ASURA_CAMCUTLOG")) sscanf(e + (e[0] == '+'), "%lld,%lld", &from, &count); }
    extern std::atomic<int64_t> g_shotFileFrame;
    const long long f = (long long)gpu_frame_number() - g_shotFileFrame.load();
    const bool log = g_shotFileFrame.load() >= 0 && f >= from && f < from + count;
    const uint32_t view = ctx.r3.u32, pm = ctx.r4.u32, po = ctx.r5.u32; const double rot = ctx.f1.f64, dist = ctx.f2.f64;
    __imp__sub_8273D000(ctx, base);
    if (!log) return;
    float d[3];
    for (int i = 0; i < 3; i++) d[i] = rdf(view + 96 + i * 4) * rdf(pm + i * 4) + rdf(view + 112 + i * 4) * rdf(pm + 16 + i * 4) + rdf(view + 128 + i * 4) * rdf(pm + 32 + i * 4);
    fprintf(stderr, "[camcut] +%lld view %08X state %08X -> %u: rot %.2f deg dist %.1f; axis dots %.4f %.4f %.4f; origin (%.1f,%.1f,%.1f) was (%.1f,%.1f,%.1f); row0 %.3f %.3f %.3f %.3f\n", f, view, pm - 576, ctx.r3.u32,
            rot, dist, d[0], d[1], d[2], rdf(view + 880), rdf(view + 884), rdf(view + 888), rdf(po), rdf(po + 4), rdf(po + 8), rdf(view + 96), rdf(view + 100), rdf(view + 104), rdf(view + 108));
}
// FSceneView's constructor (its camera-cut flag is stored at +1272): the fix below; ASURA_VIEWLOG also logs each view built as a cut, with the caller.
PPC_FUNC_IMPL(__imp__sub_82721FF0);
PPC_FUNC(sub_82721FF0) {
    const uint32_t view = ctx.r3.u32, lr = (uint32_t)ctx.lr;
    __imp__sub_82721FF0(ctx, base);
    // PlayerController.bCameraCut (+888, 0x00040000): a cinematic's director track sets it when it switches cameras (sub_824F0760) and the
    // engine's tick clears it at the end of the frame (sub_8241ED48). In BC-S140_STE_B0110 (episode 13) it is set again every frame, so every
    // view is a camera cut: it ignores its occlusion queries, nothing in it is surely visible, no LastRenderTime is stamped, and particle
    // systems go to sleep after SecondsBeforeInactive (the energy stream). Keep the flag on the first of a run of frames; after that the
    // engine's own test (sub_8273D000: a camera jump or turn) catches the cuts. ASURA_CAMCUTEVERYFRAME=1 restores the old way.
    static const bool kEveryFrame = getenv("ASURA_CAMCUTEVERYFRAME") && atoi(getenv("ASURA_CAMCUTEVERYFRAME"));
    if (lr == 0x825B4290u && !kEveryFrame) {
        static uint64_t start = 0, last = 0;
        const uint64_t fr = gpu_frame_number();
        if (rd32(view + 1272)) {
            if (last == 0 || fr > last + 2) start = fr;               // the flag was clear (or not seen) last frame: a new cut
            last = fr;
            if (fr != start) wr32(view + 1272, 0);
        } else last = 0;
    }
    static const bool kLog = getenv("ASURA_VIEWLOG") != nullptr;
    if (!kLog || !rd32(view + 1272)) return;
    static std::mutex m; static std::map<uint32_t, int> said; std::lock_guard<std::mutex> g(m);
    if (said[lr]++ < 3 || said[lr] % 300 == 0)
        fprintf(stderr, "[viewcut] f=%llu view %08X built with camera cut %08X by lr %08X (%d times)\n", (unsigned long long)gpu_frame_number(), view, rd32(view + 1272), lr, said[lr]);
}
// ASURA_VIEWLOG: the local player's view setup (sub_825B3748, r3 the ULocalPlayer): its controller's camera-cut bit (+888, 0x00040000)
// whenever it changes, with the property's name.
std::string ue_field_at(uint32_t obj, int offset, uint32_t mask);           // uescript.cpp
PPC_FUNC_IMPL(__imp__sub_825B3748);
PPC_FUNC(sub_825B3748) {
    static const bool kLog = getenv("ASURA_VIEWLOG") != nullptr;
    const uint32_t lp = ctx.r3.u32;
    if (kLog) {
        const uint32_t pc = rd32(lp + 64);
        extern uint32_t g_cutController; g_cutController = pc;
        static uint32_t last = 2; const uint32_t cut = pc ? (rd32(pc + 888) >> 18) & 1 : 0;
        if (cut != last) { last = cut; fprintf(stderr, "[viewcut] f=%llu controller %08X %s = %u (word %08X)\n", (unsigned long long)gpu_frame_number(), pc, ue_field_at(pc, 888, 0x00040000).c_str(), cut, pc ? rd32(pc + 888) : 0); }
    }
    __imp__sub_825B3748(ctx, base);
}
// ASURA_DIRLOG=+<from>,<count> (frames after ASURA_SHOTAFTERFILE's file): each director track update (sub_824F0760: r3 the track, f1 the
// position, r5 its instance), with the track's owners and the camera-target switches (PlayerController +1160's virtual) it makes.
std::string ue_obj_name(uint32_t obj);                                      // uescript.cpp
std::string ue_class_name(uint32_t obj);
PPC_FUNC_IMPL(__imp__sub_824F0760);
PPC_FUNC(sub_824F0760) {
    static long long from = -1, count = 0;
    if (from < 0) { from = 1ll << 40; if (const char* e = getenv("ASURA_DIRLOG")) sscanf(e + (e[0] == '+'), "%lld,%lld", &from, &count); }
    extern std::atomic<int64_t> g_shotFileFrame;
    const long long f = (long long)gpu_frame_number() - g_shotFileFrame.load();
    const bool log = g_shotFileFrame.load() >= 0 && f >= from && f < from + count;
    const uint32_t track = ctx.r3.u32, inst = ctx.r5.u32; const double pos = ctx.f1.f64;
    const uint32_t old = log ? rd32(inst + 60) : 0;
    __imp__sub_824F0760(ctx, base);
    if (!log) return;
    const uint32_t grp = rd32(inst + 40), seq = grp ? rd32(grp + 40) : 0;
    std::string owners;
    for (uint32_t o = track, n = 0; o && n < 5; o = rd32(o + 40), n++) owners += (n ? " < " : "") + ue_obj_name(o);
    std::string cuts;
    extern uint32_t g_cutController; const uint32_t pc = g_cutController;
    if (pc) { char b[160]; snprintf(b, sizeof b, " controller %08X word %08X driver %08X", pc, rd32(pc + 888), rd32(pc + 920)); cuts = b; }
    fprintf(stderr, "[dirlog] +%lld track %08X (%s) inst %08X action %08X %s pos %.3f old target %08X -> %08X (%s)%s\n", f, track, owners.c_str(), inst, seq, seq ? ue_obj_name(seq).c_str() : "-", pos, old,
            rd32(inst + 60), rd32(inst + 60) ? ue_obj_name(rd32(inst + 60)).c_str() : "-", cuts.c_str());
}
uint32_t g_cutController = 0;
// ASURA_OCCSTAT=1: the answers of the occlusion test below. An object can be visible without the test being sure of it (its "definite" output,
// r7): it is drawn, but its component's LastRenderTime (+464) is not stamped, and a particle system not stamped for about a second stops.
// Counts per 60 frames, by why the answer was unsure: the query was not ready, or the view ignores its queries (+3912: 08000000).
// ASURA_OCCWATCH=<text>: every answer for components whose particle template's name holds the text.
static const bool kOccStat = getenv("ASURA_OCCSTAT") != nullptr || getenv("ASURA_OCCWATCH") != nullptr;
static thread_local int t_occGot = -1;                                      // the last query read inside the test: 1 answered, 0 not ready, -1 none read
static thread_local uint32_t t_occQ = 0;
static void occ_stat(uint32_t bounds, uint32_t view, uint32_t out, uint32_t occluded) {
    static std::atomic<uint32_t> n[6]; static std::atomic<uint64_t> said{0};
    const uint64_t f = gpu_frame_number();
    const bool sure = rd32(out) != 0; const uint32_t vf = rd32(view + 3912);
    n[0]++;
    if (occluded) n[1]++; else if (sure) n[2]++; else if (vf & 0x08000000u) n[3]++; else if (t_occGot == 0) n[4]++; else n[5]++;
    if (f >= said + 60) {
        said = f;
        uint32_t c[6]; for (int i = 0; i < 6; i++) c[i] = n[i].exchange(0);
        fprintf(stderr, "[occstat] f=%llu tests %u: occluded %u, visible for sure %u, unsure %u (view ignores queries) + %u (query not ready) + %u (other)\n", (unsigned long long)f, c[0], c[1], c[2], c[3], c[4], c[5]);
    }
    static const char* kW = getenv("ASURA_OCCWATCH");
    if (!kW) return;
    const uint32_t info = rd32(bounds), comp = rd32(info + 8);
    static std::mutex m; static std::map<uint32_t, int> is;
    { std::lock_guard<std::mutex> g(m);
      auto it = is.find(comp);
      if (it == is.end()) it = is.emplace(comp, ue_component_template(comp).find(kW) != std::string::npos).first;
      if (!it->second) return; }
    fprintf(stderr, "[occwatch] f=%llu %08X view %08X occluded %u sure %d query read %d (%08X) view flags %08X info flags %08X stamp %.3f now %.3f\n", (unsigned long long)f, comp, view, occluded, sure, t_occGot, t_occQ, vf,
            rd32(info + 68), rdf(comp + 464), rdf(info + 204));
}
// sub_82748850(viewState, bounds, view, ..., out) after the frustum test: nonzero culls the object (UE3's occlusion check).
PPC_FUNC_IMPL(__imp__sub_82748850);
PPC_FUNC(sub_82748850) {
    const uint32_t prim = t_distPrim, st = ctx.r3.u32, bounds = ctx.r4.u32, view = ctx.r5.u32, out = ctx.r7.u32;
    const double f1 = ctx.f1.f64;
    t_occGot = -1;
    view_watch(view);
    __imp__sub_82748850(ctx, base);
    if (kOccStat) occ_stat(bounds, view, out, ctx.r3.u32);
    {   // ASURA_VIEWLOG=+<from>,<count> (frames after ASURA_SHOTAFTERFILE's file): each view once a frame: its family's time (+0 -> +44), its view
        // state, the time the state last rendered (+560), the flags (+3912)
        static long long from = -1, count = 0;
        if (from < 0) { from = 1ll << 40; if (const char* e = getenv("ASURA_VIEWLOG")) sscanf(e + (e[0] == '+'), "%lld,%lld", &from, &count); }
        extern std::atomic<int64_t> g_shotFileFrame;
        const long long f = (long long)gpu_frame_number() - g_shotFileFrame.load();
        if (g_shotFileFrame.load() >= 0 && f >= from && f < from + count) {
            static std::mutex m; static std::set<std::pair<long long, uint32_t>> seen;
            std::lock_guard<std::mutex> g(m);
            if (seen.insert({f, view}).second) {
                const uint32_t fam = rd32(view);
                fprintf(stderr, "[viewlog] +%lld view %08X family %08X time %.4f (+40 %.4f, +48 %.4f) state %08X last %.4f flags %08X camera cut %08X origin (%.0f,%.0f,%.0f)\n", f, view, fam, rdf(fam + 44), rdf(fam + 40), rdf(fam + 48), st,
                        rdf(st + 560), rd32(view + 3912), rd32(view + 1272), rdf(view + 880), rdf(view + 884), rdf(view + 888));
            }
        }
    }
    if (prim) fprintf(stderr, "[dist]   prim=%08X occlusion test -> %u sure %u read %d view flags %08X history %u/%u (state %08X, bounds %g,%g,%g / %g,%g,%g r=%g, f1=%g)\n", prim, ctx.r3.u32, rd32(out), t_occGot, rd32(view + 3912), rd32(st + 832 + 4), rd32(st + 832 + 8), st,
                      rdf(bounds), rdf(bounds + 4), rdf(bounds + 8), rdf(bounds + 12), rdf(bounds + 16), rdf(bounds + 20), rdf(bounds + 24), f1);
}
// D3D query GetData (sub_8299FAF8): out = sum over the query's sample blocks of (end ZPass A+B at +16/+20) - (begin at +48/+52),
// read byte-swapped; "not ready" while the ZPass words hold FFFFFEED. Logs the blocks while the dump is on.
PPC_FUNC_IMPL(__imp__sub_8299FAF8);
PPC_FUNC(sub_8299FAF8) {
    const uint32_t q = ctx.r3.u32, out = ctx.r4.u32;
    t_occQ = q;
    // An occlusion query that was issued: "visible" at once. Its answer is always that (gpu_zpd_answer), but the function first waits for the
    // GPU to pass the query's fence, and says "not ready" until then. With the GPU a frame or two behind, the game then left the object out
    // for a frame: the glow in episode 9's lightning tubes (f9_29086, frame 29,024: 8 of its draws missing, 7 new query boxes).
    // ASURA_QUERYFENCE=1: as the game does it.
    static const bool kFence = getenv("ASURA_QUERYFENCE") != nullptr || getenv("ASURA_OCCLUSION") != nullptr;
    if (!kFence && rd32(q + 4) == 9 && (g_base[q + 20] & 0x40)) {
        static std::atomic<uint32_t> early{0}, calls{0};
        calls++;
        const uint32_t dev = rd32(q), fence = rd32(q + 24);
        if (fence && rd32(dev + 11036) - fence < rd32(dev + 11036) - rd32(rd32(dev + 11024))) early++;   // the GPU has not reached it
        static std::atomic<uint64_t> said{0};
        const uint64_t f = gpu_frame_number();
        if (f >= said + 1800) { said = f; fprintf(stderr, "[query] f=%llu %u occlusion results read, %u before the GPU got there\n", (unsigned long long)f, calls.exchange(0), early.exchange(0)); }
        wr32(out, 1000u * std::max(1u, rd32(q + 148)));
        g_base[q + 20] = (uint8_t)(0x80 | (g_base[q + 20] & 0x7F));                // answered, as the function marks it
        ctx.r3.u64 = 0;
        t_occGot = 1;
        return;
    }
    __imp__sub_8299FAF8(ctx, base);
    t_occGot = ctx.r3.u32 == 0;
    if (t_distPrim && rd32(q + 4) == 9) {
        const uint32_t n = rd32(q + 148);
        std::string s;
        for (uint32_t k = 0; k < n && k < 8; k++) {
            const uint32_t p = rd32(q + 28 + k * 4);
            uint32_t a = (p & 0x1FFFFFFFu) + ((((p >> 20) & 0xFFFu) + 512) & 0x1000u) + 0xC0000000u;
            char b[160]; snprintf(b, sizeof b, " [%08X->%08X: %08X %08X %08X %08X | %08X %08X]", p, a, rd32(a + 16), rd32(a + 20), rd32(a + 48), rd32(a + 52), rd32(a), rd32(a + 32));
            s += b;
        }
        fprintf(stderr, "[dist]   GetData q=%08X ret=%u out=%d blocks=%u%s\n", q, ctx.r3.u32, (int)rd32(out), n, s.c_str());
    }
}
// While the dump is on: which objects pass (reach sub_82740AB8), and what the frustum test sub_822C3450 returns for them.
PPC_FUNC_IMPL(__imp__sub_82740AB8);
PPC_FUNC(sub_82740AB8) {
    const uint32_t comp = t_distPrim ? rd32(rd32(t_distPrim) + 8) : 0, sure = ctx.r8.u32;
    const float before = comp ? rdf(comp + 464) : 0;
    __imp__sub_82740AB8(ctx, base);
    if (t_distPrim) fprintf(stderr, "[dist]   prim=%08X passes, sure %u, LastRenderTime %.3f -> %.3f\n", t_distPrim, sure, before, rdf(comp + 464));
}
PPC_FUNC_IMPL(__imp__sub_822C3450);
PPC_FUNC(sub_822C3450) {
    const uint32_t prim = t_distPrim, frustum = ctx.r3.u32, box = ctx.r4.u32, sph = ctx.r5.u32;
    __imp__sub_822C3450(ctx, base);
    if (prim) {
        fprintf(stderr, "[dist]   prim=%08X frustum test -> %u (box %g,%g,%g / %g,%g,%g, arg %08X) frustum %08X\n", prim, ctx.r3.u32,
                rdf(box), rdf(box + 4), rdf(box + 8), rdf(box + 12), rdf(box + 16), rdf(box + 20), sph, frustum);
    }
}

// ASURA_CULLDUMP="first,last" (frames): sub_8271BCA8 decides per entry whether a scene object is drawn (the Gohma's entry stops
// being drawn as it moves away). Its entries are 64 bytes in the array at *(*this + 16352): object pointer at +0, three floats
// at +32/+36/+40 (skipped when all three square below a threshold), a flags word at +48. Logs them for those frames.
PPC_FUNC_IMPL(__imp__sub_8271BCA8);
PPC_FUNC(sub_8271BCA8) {
    static long long first = -2, last = -2;
    if (first == -2) { first = last = -1; if (const char* e = getenv("ASURA_CULLDUMP")) sscanf(e, "%lld,%lld", &first, &last); }
    const long long f = (long long)gpu_frame_number();
    if (f >= first && f <= last) {
        const uint32_t self = ctx.r3.u32, cont = rd32(self) + 16352, data = rd32(cont), num = rd32(cont + 4);
        uint32_t th = rd32(0x8207FB10 + 396); float thf; memcpy(&thf, &th, 4);
        static const bool kWatch = getenv("ASURA_CULLWATCH") != nullptr;
        if (kWatch && ctx.r4.u32 == 1 && ctx.r5.u32 == 1) {                    // the whole view-0 table, the slot this call reads
            const uint32_t vbase = rd32(self + 80), tab = vbase ? rd32(vbase + 2028) : 0;
            if (tab && num) watch_arm(tab, tab + num * 156, (ctx.r4.u32 + 1) * 28);
        }
        fprintf(stderr, "[cull] f=%lld this=%08X r4=%08X r5=%08X r6=%08X array=%08X num=%u threshold=%g\n", f, self, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, data, num, thf);
        for (uint32_t i = 0; i < num && i < 256 && data; i++) {
            const uint32_t e = data + i * 64, obj = rd32(e);
            if (obj < 0x40000000u || obj >= 0x7F000000u || IsBadReadPtr(g_base + obj, 360)) continue;
            float v[3]; for (int k = 0; k < 3; k++) { uint32_t w = rd32(e + 32 + k * 4); memcpy(&v[k], &w, 4); }
            // per view: the visibility table entry (156 bytes per object) the loop checks: its first word and the word at (r4+1)*28
            std::string vis;
            const uint32_t views = rd32(self + 84), vbase = rd32(self + 80);
            for (uint32_t j = 0; j < views && j < 4 && vbase; j++) {
                const uint32_t tab = rd32(vbase + j * 4272 + 2028);
                if (!tab) { vis += " v?=null"; continue; }
                const uint32_t ent = tab + i * 156;
                char b[48]; snprintf(b, sizeof b, " v%u=%08X/%08X", j, rd32(ent), rd32(ent + (ctx.r4.u32 + 1) * 28));
                vis += b;
            }
            fprintf(stderr, "[cull]   %u obj=%08X flags=%08X v=%g,%g,%g state=%u%s\n", i, obj, rd32(e + 48), v[0], v[1], v[2], g_base[obj + 352], vis.c_str());
        }
    }
    __imp__sub_8271BCA8(ctx, base);
}

// UE3 fatal error (appError path): prints the message and parks the thread with Sleep(INFINITE), which looks like a hang. Log it, always, and
// tell the player (report_problem: logs\fatal_<date>.txt and a message, then the process ends). ASURA_FATALHANG=1: hang as before (debugging).
PPC_FUNC_IMPL(__imp__sub_8229BB28);
PPC_FUNC(sub_8229BB28) {
    const std::string a = guest_text(ctx.r4.u32), b = guest_text(ctx.r5.u32);
    fprintf(stderr, "[fatal] %s | %s (lr=%08X)\n", a.c_str(), b.c_str(), (uint32_t)ctx.lr);
    fflush(stderr);
    if (!getenv("ASURA_FATALHANG")) {
        char lr[32]; snprintf(lr, sizeof lr, " (lr=%08X)", (uint32_t)ctx.lr);
        report_problem("fatal", "Asura's Wrath stopped with a fatal error from the game.", a + (b.empty() ? "" : " | " + b) + lr);
    }
    __imp__sub_8229BB28(ctx, base);
}

// ASURA_QTELOG=1: the natives behind QTEs ("Synchronic" cinematic tracks, BCPlayerInput's button bookkeeping, the input judge). Each
// logs this, its result word and the frame, but only when the result changes for that object, so per-frame polling stays readable.
// Native addresses come from the name table at 831FF598-831FF9DC (name, function pairs).
static bool qtelog_on() { static const bool on = getenv("ASURA_QTELOG") != nullptr; return on; }
static void qtelog(const char* name, uint32_t self, uint32_t result) {
    static std::mutex m; static std::map<std::pair<const char*, uint32_t>, uint32_t> last;
    std::lock_guard<std::mutex> g(m);
    auto key = std::make_pair(name, self);
    auto it = last.find(key);
    if (it != last.end() && it->second == result) return;
    last[key] = result;
    fprintf(stderr, "[qtelog] f=%llu %s this=%08X -> %08X\n", (unsigned long long)gpu_frame_number(), name, self, result);
}
// ASURA_SYNCLOG=1: the timed, graded QTEs (a shrinking ring, rated by timing) are "Synchronic" matinee tracks, BCInterpTrackSynchronic,
// whose UnrealScript polls the five natives below each frame. They are not BCSeqAct_InputDivergence actions, so ASURA_QTESKIP and the
// judge-based ASURA_AUTOQTE don't see them. Each change of a native's result is logged with the frame, the input clock (ms, as
// ASURA_INPUTREC writes it) and the pad state the game was last given; at each change of IsInputStart / IsInputOk / IsInputEnd the
// track's properties are dumped ([props]), to find its button and timing fields. Episode 1 has none; a later episode is needed.
static bool synclog_on() { static const bool on = getenv("ASURA_SYNCLOG") != nullptr; return on; }
static void synclog(const char* name, uint32_t self, uint32_t result) {
    static std::mutex m; static std::map<std::pair<const char*, uint32_t>, uint32_t> last;
    std::lock_guard<std::mutex> g(m);
    auto key = std::make_pair(name, self);
    auto it = last.find(key);
    if (it != last.end() && it->second == result) return;
    last[key] = result;
    uint32_t input_last_pad(); uint32_t input_clock_ms();
    const uint32_t pad = input_last_pad();
    fprintf(stderr, "[sync] f=%llu ms=%u %s this=%08X -> %08X (pad buttons %04X LT %u RT %u)\n", (unsigned long long)gpu_frame_number(), input_clock_ms(),
            name, self, result, pad & 0xFFFF, (pad >> 16) & 0xFF, pad >> 24);
    if (strstr(name, "Synchronic.IsInput")) { void ue_dump_props(uint32_t, const char*); ue_dump_props(self, name); }
}
// Story Mode's automatic QTEs (ASURA_QTESKIP / the Options row) for Synchronic tracks: when a track's IsInputOk turns true, its button
// is pressed for 0.1 s at the moment the ring closes, 0.78 s of game time later. Measured in the user's episode 3 run
// (logs\rec_20261113_134034): IsInputOk turns true at each window's start on the matinee; a press 0.77 s after it was rated EXCELLENT,
// one at 0.47 s GREAT (the track's RankTimeA 0.1 / RankTimeB 0.3 around the close), and the ring visibly closes at about 0.8 s.
// Game time, not wall time: episode 3's first window opens a help popup that pauses the game until A closes it, and a press timed in
// wall time landed during the pause and got no grade. The script polls IsInputOk once per game tick, so the time between polls is
// counted (each gap capped at 0.1 s; no polls while paused), as the QTE skip's wait does (uescript.cpp).
// The window's button is the first dword of its Tracks entry (0x18 bytes: {button, 1, start, end, 0, flags}; the active one has flags
// 0x40000000): 0 is Y, the only one seen so far. Other codes are logged and not pressed (map them when seen).
// ASURA_SYNCDELAY=<ms> changes the 780 ms.
// ASURA_SYNCHIDE (on by default with the automatic QTEs; ASURA_SYNCHIDE=0 keeps the prompt): the track shows its prompt, ring and grade
// through its InHUD reference (BCHUD); with InHUD cleared the script has no HUD to show them on.
// The track's natives are polled every game tick while it plays. The Scaleform movie still draws its Y icon without the HUD, so the
// renderer leaves that icon out while a track was polled in the last 0.3 s (xenos.cpp qte_note_texture, synchronic_hiding).
static std::atomic<long long> g_syncPollQpc{0};
bool synchronic_hide_enabled() {                                        // Story Mode with the prompts hidden (ASURA_SYNCHIDE, on by default)
    static const bool kHide = [] { const char* e = getenv("ASURA_SYNCHIDE"); return !e || atoi(e) != 0; }();
    bool story_qteskip();
    return kHide && story_qteskip();
}
bool synchronic_hiding() {
    const long long t = g_syncPollQpc.load();
    if (!t) return false;
    LARGE_INTEGER q, f; QueryPerformanceCounter(&q); QueryPerformanceFrequency(&f);
    return (double)(q.QuadPart - t) / (double)f.QuadPart < 0.3;
}
static void synchronic_hide(uint32_t self) {
    static const bool kHide = [] { const char* e = getenv("ASURA_SYNCHIDE"); return !e || atoi(e) != 0; }();
    bool story_qteskip();
    // the time of the last poll, in every mode: ASURA_AUTOQTE (xam.cpp qte_from_icons) leaves the track's Y icon to the timed press
    { LARGE_INTEGER q; QueryPerformanceCounter(&q); g_syncPollQpc = q.QuadPart; }
    if (!kHide || !story_qteskip()) return;
    int ue_object_field(uint32_t obj, const char* name);
    const int hOff = ue_object_field(self, "InHUD");
    if (hOff < 0 || !rd32(self + hOff)) return;
    wr32(self + hOff, 0);
    fprintf(stderr, "[syncauto] f=%llu track %08X: InHUD cleared (prompt hidden)\n", (unsigned long long)gpu_frame_number(), self);
}
static void synchronic_auto(const char* name, uint32_t self, uint32_t result) {
    if (strncmp(name, "Synchronic.", 11) == 0) synchronic_hide(self);
    if (strcmp(name, "Synchronic.IsInputOk") != 0) return;
    struct State { uint32_t last = 0; bool armed = false; double elapsed = 0; LARGE_INTEGER at{}; uint16_t button = 0; uint32_t window = 0; };
    static std::mutex m; static std::map<uint32_t, State> states;
    static const double kQpf = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return (double)f.QuadPart; }();
    static const double kDelay = (getenv("ASURA_SYNCDELAY") ? atoi(getenv("ASURA_SYNCDELAY")) : 780) / 1000.0;
    LARGE_INTEGER now; QueryPerformanceCounter(&now);
    std::lock_guard<std::mutex> g(m);
    State& st = states[self];
    const uint32_t prev = st.last; st.last = result;
    if (result != 1) { st.armed = false; return; }
    if (prev != 1) {                                                        // the window opened: find its button, start counting
        bool story_qteskip();
        // also with the judge-based ASURA_AUTOQTE (testing): it never saw these tracks, so their Y prompts went unanswered (the
        // user's episode 16 run, logs\rec_20261122_101610: 9 Y windows, all left to the player)
        static const bool kAuto = [] { const char* e = getenv("ASURA_AUTOQTE"); return e && *e && strcmp(e, "0") != 0; }();
        if (!story_qteskip() && !kAuto) return;
        int ue_object_field(uint32_t obj, const char* name);
        const int tOff = ue_object_field(self, "Tracks");
        uint32_t code = 0, idx = 0;
        if (tOff >= 0) {
            const uint32_t data = rd32(self + tOff), n = rd32(self + tOff + 4);
            for (uint32_t i = 0; i < n && i < 32 && data; i++) if (rd32(data + i * 0x18 + 0x14) & 0x40000000u) { idx = i; break; }
            if (data && n) code = rd32(data + idx * 0x18);
        }
        static const uint16_t kButtons[] = { 0x8000 /* Y */ };
        if (code >= sizeof kButtons / sizeof kButtons[0]) {
            fprintf(stderr, "[syncauto] f=%llu track %08X window %u: button code %u not known yet, left to the player\n", (unsigned long long)gpu_frame_number(), self, idx, code);
            return;
        }
        st.armed = true; st.elapsed = 0; st.at = now; st.button = kButtons[code]; st.window = idx;
        return;
    }
    if (!st.armed) return;
    const double gap = (now.QuadPart - st.at.QuadPart) / kQpf;
    st.at = now;
    st.elapsed += gap < 0.1 ? gap : 0.1;
    if (st.elapsed < kDelay) return;
    st.armed = false;
    void input_press_at(uint16_t buttons, uint32_t delayMs, uint32_t holdMs);
    input_press_at(st.button, 0, 100);
    fprintf(stderr, "[syncauto] f=%llu track %08X window %u: pressed %04X after %.2f s of game time\n", (unsigned long long)gpu_frame_number(), self, st.window, st.button, st.elapsed);
}
#define QTE_HOOK(addr, label) \
    PPC_FUNC_IMPL(__imp__sub_##addr); \
    PPC_FUNC(sub_##addr) { \
        const uint32_t self = ctx.r3.u32, res = ctx.r5.u32; \
        __imp__sub_##addr(ctx, base); \
        if (qtelog_on()) qtelog(label, self, res ? rd32(res) : 0xFFFFFFFFu); \
        if (synclog_on()) synclog(label, self, res ? rd32(res) : 0xFFFFFFFFu); \
        if (res) synchronic_auto(label, self, rd32(res)); \
    }
QTE_HOOK(82950A10, "Synchronic.IsStartTrack")
QTE_HOOK(82950B50, "Synchronic.IsEndTrack")
QTE_HOOK(82950C80, "Synchronic.IsInputOk")
QTE_HOOK(82950DA8, "Synchronic.IsInputStart")
QTE_HOOK(82950E60, "Synchronic.IsInputEnd")
PPC_FUNC_IMPL(__imp__sub_824BA210);
static std::atomic<uint32_t> g_qteJudge{0};
PPC_FUNC(sub_824BA210) {                                                    // ABCInputJudgeSystem::execCheckMissInput: calls vtable+888
    const uint32_t self = ctx.r3.u32, res = ctx.r5.u32;
    __imp__sub_824BA210(ctx, base);
    g_qteJudge = self;
    if (!qtelog_on()) return;
    static bool namesScanned = false;
    if (!namesScanned) {                                                    // once: where the controller key names sit, and the words before them
        namesScanned = true;
        static const char kKey[] = "XboxTypeS_";
        for (uint32_t pg = 0x40000000u; pg < 0x50000000u; pg += 0x10000) {
            if (IsBadReadPtr(g_base + pg, 0x10000)) continue;
            const uint8_t* p = g_base + pg;
            for (uint32_t o = 16; o + 40 < 0x10000; o++) {
                if (p[o] != 'X' || memcmp(p + o, kKey, 10)) continue;
                char name[48] = {}; for (int k = 0; k < 47 && p[o + k] >= 32 && p[o + k] < 127; k++) name[k] = (char)p[o + k];
                fprintf(stderr, "[qtename] %08X %-32s before: %08X %08X %08X %08X\n", pg + o, name, rd32(pg + o - 16), rd32(pg + o - 12), rd32(pg + o - 8), rd32(pg + o - 4));
            }
        }
    }
    {   // the pressed-input mask the judge compares against (judge+468 -> +1056), and each active entry's input codes (bytes at *entry+0)
        static uint32_t lastMask = 0xFFFFFFFFu;
        const uint32_t src = rd32(self + 468), mask = src ? rd32(src + 1056) : 0;
        std::string codes;
        const uint32_t data = rd32(self + 0x1C4), n = rd32(self + 0x1C8);
        for (uint32_t i = 0; i < n && i < 4 && data; i++) {
            const uint32_t e = data + i * 92, cp = rd32(e), cn = rd32(e + 4);
            codes += " [kind " + std::to_string(g_base[e + 12]) + " miss " + std::to_string(g_base[e + 28]) + " pos " + std::to_string(rd32(e + 52)) + " codes";
            for (uint32_t k = 0; k < cn && k < 8 && cp; k++) codes += " " + std::to_string(g_base[cp + k]);
            codes += "]";
        }
        if (mask != lastMask) { lastMask = mask; fprintf(stderr, "[qtemask] f=%llu mask=%08X%s\n", (unsigned long long)gpu_frame_number(), mask, codes.c_str()); }
    }
    // Each frame of a QTE: when the judge's prompt lists change, dump their elements and each element's input list (+0x20 {data, count, max}).
    static uint32_t lastSig = 0;
    uint32_t sig = 0;
    for (uint32_t arr : { 0x1C4u, 0x1E4u }) sig = sig * 31 + rd32(self + arr) * 7 + rd32(self + arr + 4);
    if (sig == lastSig) return;
    lastSig = sig;
    for (uint32_t arr : { 0x1C4u, 0x1E4u }) {
        const uint32_t data = rd32(self + arr), n = rd32(self + arr + 4);
        fprintf(stderr, "[qtelist] f=%llu list +%X: %u entries at %08X\n", (unsigned long long)gpu_frame_number(), arr, n, data);
        for (uint32_t i = 0; i < n && i < 8 && data && !IsBadReadPtr(g_base + data + i * 0x60, 0x60); i++) {
            std::string e = "[qtelist]   entry:"; char b[16];
            for (uint32_t o = 0; o < 0x60; o += 4) { snprintf(b, sizeof b, " %08X", rd32(data + i * 0x60 + o)); e += b; }
            fprintf(stderr, "%s\n", e.c_str());
            for (uint32_t ao : { 0x00u, 0x20u }) {                           // the element's two arrays {data, count, max}: 0x20 bytes per item shown
                const uint32_t in = rd32(data + i * 0x60 + ao), cnt = rd32(data + i * 0x60 + ao + 4);
                if (!in || !cnt || cnt > 8 || IsBadReadPtr(g_base + in, cnt * 0x20)) continue;
                std::string q = "[qtelist]     array +" + std::to_string(ao) + ":";
                for (uint32_t o = 0; o < cnt * 0x20; o += 4) { snprintf(b, sizeof b, " %08X", rd32(in + o)); q += b; }
                fprintf(stderr, "%s\n", q.c_str());
            }
        }
    }
}
// The judge, for xam.cpp's QTE answers: null unless it still looks like one (its vtable), since the actor goes away between levels.
bool ue_readable(uint32_t a, uint32_t n);                                  // uescript.cpp
uint32_t qte_judge() {
    // Forgotten once it is gone (execCheckMissInput sets it again). Asking IsBadReadPtr on every input poll faulted twice a frame from the
    // unloading of its level to the next QTE, and each fault wrote a crash report to the log.
    uint32_t j = g_qteJudge.load();
    if (!j) return 0;
    if (ue_readable(j, 0x200) && rd32(j) == 0x8219BBC8u) return j;
    g_qteJudge.compare_exchange_strong(j, 0);
    return 0;
}
// Called by the renderer when the on-screen QTE prompts change: dumps the judge object (ASURA_QTELOG), to find where it keeps the
// expected input and its result.
void qte_judge_dump(const char* why) {
    const uint32_t j = g_qteJudge.load();
    if (!qtelog_on() || !j) return;
    std::string s = "[qtejudge] f=" + std::to_string(gpu_frame_number()) + " " + why + " " ;
    char b[16];
    for (uint32_t o = 0; o < 0x600; o += 4) { snprintf(b, sizeof b, "%08X ", rd32(j + o)); s += b; }
    fprintf(stderr, "%s\n", s.c_str());
    for (uint32_t arr : { 0x19Cu, 0x1C4u, 0x1E4u }) {                       // TArrays {data, count, max}: their elements (0x60 bytes each shown)
        const uint32_t data = rd32(j + arr), n = rd32(j + arr + 4);
        if (!data || n == 0 || n > 16 || IsBadReadPtr(g_base + data, 0x60 * n)) continue;
        std::string e = "[qtejudge]   array +" + std::to_string(arr) + " (" + std::to_string(n) + "):";
        for (uint32_t o = 0; o < 0x60 * n && o < 0x200; o += 4) { snprintf(b, sizeof b, " %08X", rd32(data + o)); e += b; }
        fprintf(stderr, "%s\n", e.c_str());
        for (uint32_t po : { 0x00u, 0x20u }) {                               // the element's pointers: what they point at
            const uint32_t p = rd32(data + po);
            if (p < 0x40000000u || p >= 0x50000000u || IsBadReadPtr(g_base + p, 0x100)) continue;
            std::string q = "[qtejudge]     *+" + std::to_string(po) + " " + std::to_string(p) + ":";
            for (uint32_t o = 0; o < 0x100; o += 4) { snprintf(b, sizeof b, " %08X", rd32(p + o)); q += b; }
            fprintf(stderr, "%s\n", q.c_str());
        }
    }
}
QTE_HOOK(824B8218, "PlayerInput.UpdateInputList")
QTE_HOOK(82929340, "PlayerInput.UpdateButtonInputCondition")
QTE_HOOK(829293F8, "PlayerInput.SetPressedButton")
QTE_HOOK(82929488, "PlayerInput.SetRepeatButton")
QTE_HOOK(82929518, "PlayerInput.SetReleaseButton")
QTE_HOOK(829295A8, "PlayerInput.ResetRepeatButton")
// The judge's input code -> pressed-mask bit (an UnrealScript function called by name); logged once per code (ASURA_QTELOG).
PPC_FUNC_IMPL(__imp__sub_8291C430);
PPC_FUNC(sub_8291C430) {
    const uint32_t code = ctx.r4.u32 & 0xFF;
    __imp__sub_8291C430(ctx, base);
    if (qtelog_on()) {
        static std::mutex m; static std::map<uint32_t, uint32_t> seen;
        std::lock_guard<std::mutex> g(m);
        if (!seen.count(code) || seen[code] != ctx.r3.u32) { seen[code] = ctx.r3.u32; fprintf(stderr, "[qtecode] f=%llu code %u -> bit %d\n", (unsigned long long)gpu_frame_number(), code, (int)ctx.r3.u32); }
    }
}

// UE3's rotation matrices take sine and cosine from a 16384-entry table (GMath, at 83297C58) indexed by angle >> 2, so every angle
// snaps to 4 rotator units (0.022 degrees). The camera's rotator also round-trips through such a matrix, so the view turns in steps:
// in the episode 9 credits shot (a telephoto lens, ~6 degree field) each step moves the picture ~3.5 px at 1080p every few frames,
// which reads as shimmer on the ships' fine detail. sub_82265830 is FRotationTranslationMatrix(out r3, rotator r4, origin r5);
// this is the same function with exact sine and cosine. ASURA_TABLETRIG keeps the table; ASURA_TRIGCHECK compares this code,
// table-driven, against the original on the first calls.
static float trig_table(int32_t a) { return rdf(0x83297C58u + (uint32_t)(((a >> 2) & 0x3FFF) * 4)); }
static void rot_trans_matrix(uint8_t* base, uint32_t out, uint32_t rot, uint32_t org, bool table) {
    const int32_t P = (int32_t)rd32(rot), Y = (int32_t)rd32(rot + 4), R = (int32_t)rd32(rot + 8);
    auto S = [&](int32_t a) { return table ? trig_table(a) : (float)std::sin(a * (6.283185307179586 / 65536.0)); };
    auto C = [&](int32_t a) { return table ? trig_table(a + 16384) : (float)std::cos(a * (6.283185307179586 / 65536.0)); };
    const float SP = S(P), CP = C(P), SY = S(Y), CY = C(Y), SR = S(R), CR = C(R);
    float m[16];
    const float crsy = CR * SY, sysp = SY * SP, cpsr = CP * SR, cysp = CY * SP, cycr = CY * CR, crsysp = crsy * SP, sysr = SY * SR;
    m[0] = CY * CP;  m[1] = CP * SY;  m[2] = SP;  m[3] = 0.0f;
    m[4] = std::fmaf(cysp, SR, -crsy);  m[5] = std::fmaf(sysp, SR, cycr);  m[6] = -cpsr;  m[7] = 0.0f;
    m[8] = -std::fmaf(cycr, SP, sysr);  m[9] = std::fmaf(CY, SR, -crsysp);  m[10] = CP * CR;  m[11] = 0.0f;
    m[12] = rdf(org); m[13] = rdf(org + 4); m[14] = rdf(org + 8); m[15] = 1.0f;
    for (int k = 0; k < 16; k++) { uint32_t w; memcpy(&w, &m[k], 4); wr32(out + k * 4, w); }
}
PPC_FUNC_IMPL(__imp__sub_82265830);
PPC_FUNC(sub_82265830) {
    static const bool table = getenv("ASURA_TABLETRIG") != nullptr;
    static const bool check = getenv("ASURA_TRIGCHECK") != nullptr;
    if (check) {
        static std::atomic<int> n{ 0 };
        if (n.fetch_add(1) < 20000) {
            const uint32_t out = ctx.r3.u32, rot = ctx.r4.u32, org = ctx.r5.u32;
            __imp__sub_82265830(ctx, base);
            uint32_t ref[16]; for (int k = 0; k < 16; k++) ref[k] = rd32(out + k * 4);
            rot_trans_matrix(base, out, rot, org, true);
            static std::atomic<int> bad{ 0 };
            for (int k = 0; k < 16; k++) if (rd32(out + k * 4) != ref[k] && bad.fetch_add(1) < 20)
                fprintf(stderr, "[trigcheck] element %d: original %08X, ours %08X (rot %d,%d,%d)\n", k, ref[k], rd32(out + k * 4), (int)rd32(rot), (int)rd32(rot + 4), (int)rd32(rot + 8));
            if (n.load() == 20000) fprintf(stderr, "[trigcheck] 20000 calls compared, %d mismatching elements\n", bad.load());
            for (int k = 0; k < 16; k++) wr32(out + k * 4, ref[k]);
            return;
        }
    }
    rot_trans_matrix(base, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, table);
}// sub_82301B68 is FInverseRotationMatrix(out r3, rotator r4), the view rotation: Yaw(-yaw) * Pitch(-pitch) * Roll(-roll), the
// original multiplying the three with VMX. Exact sine and cosine as above; ASURA_TRIGCHECK compares the table-driven version.
static void inv_rot_matrix(uint32_t out, uint32_t rot, bool table) {
    const int32_t P = (int32_t)rd32(rot), Y = (int32_t)rd32(rot + 4), R = (int32_t)rd32(rot + 8);
    auto S = [&](int32_t a) -> double { return table ? trig_table(a) : std::sin(a * (6.283185307179586 / 65536.0)); };
    auto C = [&](int32_t a) -> double { return table ? trig_table(a + 16384) : std::cos(a * (6.283185307179586 / 65536.0)); };
    const double SP = S(P), CP = C(P), SY = S(Y), CY = C(Y), SR = S(R), CR = C(R);
    const double Ym[4][4] = { { CY, -SY, 0, 0 }, { SY, CY, 0, 0 }, { 0, 0, 1, 0 }, { 0, 0, 0, 1 } };
    const double Pm[4][4] = { { CP, 0, -SP, 0 }, { 0, 1, 0, 0 }, { SP, 0, CP, 0 }, { 0, 0, 0, 1 } };
    const double Rm[4][4] = { { 1, 0, 0, 0 }, { 0, CR, SR, 0 }, { 0, -SR, CR, 0 }, { 0, 0, 0, 1 } };
    double T[4][4], M[4][4];
    for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) { T[i][j] = 0; for (int k = 0; k < 4; k++) T[i][j] += Ym[i][k] * Pm[k][j]; }
    for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) { M[i][j] = 0; for (int k = 0; k < 4; k++) M[i][j] += T[i][k] * Rm[k][j]; }
    for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) { float v = (float)M[i][j]; uint32_t w; memcpy(&w, &v, 4); wr32(out + (i * 4 + j) * 4, w); }
}
PPC_FUNC_IMPL(__imp__sub_82301B68);
PPC_FUNC(sub_82301B68) {
    static const bool table = getenv("ASURA_TABLETRIG") != nullptr;
    static const bool check = getenv("ASURA_TRIGCHECK") != nullptr;
    if (check) {
        static std::atomic<int> n{ 0 };
        if (n.fetch_add(1) < 5000) {
            const uint32_t out = ctx.r3.u32, rot = ctx.r4.u32;
            __imp__sub_82301B68(ctx, base);
            float ref[16]; for (int k = 0; k < 16; k++) ref[k] = rdf(out + k * 4);
            inv_rot_matrix(out, rot, true);
            static std::atomic<int> bad{ 0 };
            for (int k = 0; k < 16; k++) if (std::fabs(rdf(out + k * 4) - ref[k]) > 2e-6f && bad.fetch_add(1) < 20)
                fprintf(stderr, "[trigcheck] inverse element %d: original %.9g, ours %.9g (rot %d,%d,%d)\n", k, ref[k], rdf(out + k * 4), (int)rd32(rot), (int)rd32(rot + 4), (int)rd32(rot + 8));
            if (n.load() == 5000) fprintf(stderr, "[trigcheck] inverse: 5000 calls compared, %d elements off by more than 2e-6\n", bad.load());
            for (int k = 0; k < 16; k++) { uint32_t w; memcpy(&w, &ref[k], 4); wr32(out + k * 4, w); }
            return;
        }
    }
    inv_rot_matrix(ctx.r3.u32, ctx.r4.u32, table);
}

// ASURA_VISLOG (debug): Matinee visibility changes (InterpTrackVisibility's key handler, sub_824F7D98: UpdateTrack is vtable slot 85,
// sub_824E7ED0, which calls slot 87), with the frame, the track position and the actor's name and Location; each movement track's
// keys once (below); and the holds over baked cuts. Movement tracks do nothing in UpdateTrack here (slot 87 is empty): their actors
// (Physics 7, PHYS_Interpolating) move in their own tick, through GetLocationAtTime (slot 102, sub_824EC130).
bool ue_track_actor(uint32_t trInst, uint32_t& actor, std::string& name, float loc[3], int& hidden);   // uescript.cpp
uint64_t xma_log_frame();                                                                              // xenos.cpp
static std::string SF(const char* fmt, ...) { char buf[1024]; va_list a; va_start(a, fmt); vsnprintf(buf, sizeof(buf), fmt, a); va_end(a); return buf; }
static const bool kVisLog = getenv("ASURA_VISLOG") != nullptr;
PPC_FUNC_IMPL(__imp__sub_824F7D98);
PPC_FUNC(sub_824F7D98) {
    if (!kVisLog) { __imp__sub_824F7D98(ctx, base); return; }
    const uint32_t tr = ctx.r5.u32; const float pos = (float)ctx.f1.f64, last = rdf(tr + 64); const uint32_t jump = ctx.r6.u32, lr = (uint32_t)ctx.lr;
    uint32_t a = 0; std::string n; float l0[3] = {}, l1[3] = {}; int h0 = -1, h1 = -1;
    const bool ok = ue_track_actor(tr, a, n, l0, h0);
    __imp__sub_824F7D98(ctx, base);
    if (ok) ue_track_actor(tr, a, n, l1, h1);
    if (ok && h0 != h1)
        fprintf(stderr, "[vislog] f=%llu vis %s %s pos %.4f last %.4f jump %u lr %08X at (%.0f,%.0f,%.0f)\n", (unsigned long long)xma_log_frame(), n.c_str(),
                h1 ? "HIDE" : "SHOW", pos, last, jump, lr, l1[0], l1[1], l1[2]);
}
// Cutscene cuts in baked movement. The cinematics' InterpTrackMove curves are baked at 30 keys a second (episode 1's opening: 450 keys
// over 15 s, one every 1/30 s), and an actor that must be somewhere else in the next shot jumps there between two adjacent keys: the
// cutscene ships fly-bys are set up that way. At 30 fps the game samples on (or very near) the keys and never sees the jump; at 60 fps
// every other frame falls halfway between two keys, so the ship is drawn for one frame at a point between its two places (and turned
// partway), in view of the shot: the one-frame phantom ships (capture f9_5104, frames 4989 and 5029). When the time falls
// inside a one-key interval whose step (position, or rotation) is far larger than the steps before and after it, this holds the
// earlier key, as 30 fps does. Off with ASURA_NOMATINEEHOLD.
static float key_step(uint32_t pts, uint32_t i, bool rot) {
    const uint32_t a = pts + i * 44 + 4, b = a + 44;
    if (!rot) { const float dx = rdf(b) - rdf(a), dy = rdf(b + 4) - rdf(a + 4), dz = rdf(b + 8) - rdf(a + 8); return sqrtf(dx * dx + dy * dy + dz * dz); }
    float m = 0;
    for (int k = 0; k < 3; k++) { float d = fabsf(fmodf(rdf(b + k * 4) - rdf(a + k * 4), 360.0f)); if (d > 180.0f) d = 360.0f - d; m = std::max(m, d); }
    return m;
}
static bool key_cut(uint32_t pts, uint32_t num, uint32_t i, bool rot) {      // is the step from key i to i + 1 a jump?
    const float s = key_step(pts, i, rot), minJump = rot ? 20.0f : 1000.0f;
    if (s < minJump) return false;
    const float before = i > 0 ? key_step(pts, i - 1, rot) : 0.0f, after = i + 2 < num ? key_step(pts, i + 1, rot) : 0.0f;
    return s > 3.0f * std::max(before, after);
}
static void matinee_hold_cut(PPCContext& ctx) {
    static const bool kOff = getenv("ASURA_NOMATINEEHOLD") != nullptr;
    if (kOff) return;
    const uint32_t tr = ctx.r3.u32;
    const float t = (float)ctx.f1.f64;
    for (int track = 0; track < 2; track++) {                                // PosTrack, then EulerTrack
        const uint32_t pts = rd32(tr + 104 + track * 16), num = rd32(tr + 108 + track * 16);
        if (num < 2 || num > 100000 || !pts) continue;
        uint32_t lo = 0, hi = num - 1;                                       // the last key at or before t
        if (t <= rdf(pts) || t >= rdf(pts + hi * 44)) continue;
        while (hi - lo > 1) { const uint32_t mid = (lo + hi) / 2; if (rdf(pts + mid * 44) <= t) lo = mid; else hi = mid; }
        const float k0 = rdf(pts + lo * 44), k1 = rdf(pts + hi * 44);
        if (t <= k0 || k1 - k0 > 0.05f || !key_cut(pts, num, lo, track == 1)) continue;
        if (kVisLog) fprintf(stderr, "[vislog] f=%llu hold track %08X %s jump: time %.4f -> key %.4f (next %.4f)\n", (unsigned long long)xma_log_frame(), tr,
                             track ? "rotation" : "position", t, k0, k1);
        ctx.f1.f64 = k0;
        return;
    }
}
// InterpTrackMove::GetLocationAtTime (vtable slot 102): r3 track, r4 track instance, f1 time. ASURA_VISLOG: each track's position keys
// once (PosTrack points at +104, count +108, 44 bytes each: time, value, tangents, mode), with the actor.
PPC_FUNC_IMPL(__imp__sub_824EC130);
PPC_FUNC(sub_824EC130) {
    if (kVisLog) {
        static std::map<uint32_t, int> seen;
        const uint32_t tr = ctx.r3.u32;
        if (!seen.count(tr)) {
            seen[tr] = 1;
            uint32_t a = 0; std::string n; float l[3]; int h;
            if (!ue_track_actor(ctx.r4.u32, a, n, l, h)) n = "?";
            const uint32_t pts = rd32(tr + 104), num = rd32(tr + 108);
            std::string s = SF("[movekeys] f=%llu track %08X actor %s r5=%08X r6=%08X keys %u:", (unsigned long long)xma_log_frame(), tr, n.c_str(), ctx.r5.u32, ctx.r6.u32, num);
            for (uint32_t i = 0; i < num && i < 40; i++) { const uint32_t p = pts + i * 44; s += SF(" [%.4f (%.0f,%.0f,%.0f) m%u]", rdf(p), rdf(p + 4), rdf(p + 8), rdf(p + 12), g_base[p + 40]); }
            fprintf(stderr, "%s\n", s.c_str());
        }
    }
    matinee_hold_cut(ctx);
    __imp__sub_824EC130(ctx, base);
}

// ---- volumes: music, voices, everything else (asura.ini volmusic / volvoice / volsfx, the launcher's sliders) ----
// UE3 sorts every sound into a sound class and keeps two maps of them in the AudioDevice: SoundClasses (+244, FName -> USoundClass, its own
// Volume at +60) and the volumes to play with (+424: 48-byte entries, FName then Volume at +8), which sub_82409560 (ParseSoundClasses) fills
// in from the classes, parents' volumes multiplied down to their children. It runs at start, at every sound mode change and whenever the game
// sets a class's volume. Scaling the result after each run leaves the game's own volume handling as it is.
// ASURA_VOLLOG=1 lists every class with its volume and which slider it follows.
std::string ue_name(uint32_t idx, uint32_t number);
int settings_volume(int kind);
static int volume_kind(std::string n) {
    for (char& c : n) c = (char)tolower((unsigned char)c);
    auto has = [&](const char* s) { return n.find(s) != std::string::npos; };
    return has("music") || has("bgm") ? 0 : has("voice") || has("dialog") || has("speech") || n == "vo" || n.rfind("vo_", 0) == 0 ? 1 : 2;
}
PPC_FUNC_IMPL(__imp__sub_82409560);
PPC_FUNC(sub_82409560) {
    const uint32_t dev = ctx.r3.u32;
    __imp__sub_82409560(ctx, base);
    static const int vol[3] = { settings_volume(0), settings_volume(1), settings_volume(2) };
    static const bool kLog = getenv("ASURA_VOLLOG") != nullptr;
    if (vol[0] == 100 && vol[1] == 100 && vol[2] == 100 && !kLog) return;
    const uint32_t data = rd32(dev + 424), n = rd32(dev + 428);
    if (!data || n > 256) return;
    static int said = 0;
    if (kLog && said < 3) fprintf(stderr, "[volume] %u sound classes; music %d%%, voices %d%%, the rest %d%%\n", n, vol[0], vol[1], vol[2]);
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t e = data + i * 48;
        const std::string name = ue_name(rd32(e), rd32(e + 4));
        const int k = volume_kind(name);
        PPCRegister v; v.u32 = rd32(e + 8);
        const float was = v.f32;
        if (!(was >= 0.0f && was < 100.0f)) continue;
        v.f32 = was * (float)vol[k] / 100.0f;
        wr32(e + 8, v.u32);
        if (kLog && said < 3) fprintf(stderr, "[volume]   %-28s %.3f -> %.3f (%s)\n", name.c_str(), was, v.f32, k == 0 ? "music" : k == 1 ? "voices" : "the rest");
    }
    said++;
}

// ---- the texture streaming pool ----
// UE3 keeps its streamed textures in one block of physical memory, reserved here at start (FTexturePool, the size in r4): 160 MB, what the console could spare. Full, it kept swapping textures' detail levels
// in and out: columns in episode 9 changing every 5 frames (f9_27856), the ground in episode 13 sharpening late (f9_45735), and the copies behind
// it all. The host has the whole 512 MB of physical addresses for what the console also needed for code and heap, and no play session got past
// 241 MB, so the pool is 352 MB here. ASURA_TEXPOOL=<MB> asks for another size (0: the game's); ASURA_TEXPOOLLOG=1 reports the pool, the streaming manager's limits and the physical memory left.
uint32_t phys_used_pages();
PPC_FUNC_IMPL(__imp__sub_828CCE78);
PPC_FUNC(sub_828CCE78) {
    const uint32_t asked = ctx.r4.u32, self = ctx.r3.u32;
    static const int kMb = getenv("ASURA_TEXPOOL") ? atoi(getenv("ASURA_TEXPOOL")) : 352;
    if (kMb > 0) ctx.r4.u64 = (uint32_t)kMb << 20;
    const uint32_t size = ctx.r4.u32, before = phys_used_pages();
    __imp__sub_828CCE78(ctx, base);
    fprintf(stderr, "[texpool] the game asked for %.1f MB, given %.1f MB (pool at %08X); physical memory used %.1f MB before, %.1f MB after\n", asked / 1048576.0, size / 1048576.0,
            rd32(self + 8), before / 256.0, phys_used_pages() / 256.0);
}
PPC_FUNC_IMPL(__imp__sub_82429708);
PPC_FUNC(sub_82429708) {
    const uint32_t m = ctx.r3.u32;
    __imp__sub_82429708(ctx, base);
    auto f = [](uint32_t a) { PPCRegister v; v.u32 = rd32(a); return v.f32; };
    fprintf(stderr, "[texpool] streaming: pool %d, margin %.1f MB, hysteresis %.1f MB, drop mips %.1f MB, stop increasing %.1f MB, stop streaming %.1f MB, evict %.1f MB, fudge %.2f +%.2f -%.2f\n",
            (int)rd32(m + 536), (int)rd32(m + 420) / 1048576.0, (int)rd32(m + 424) / 1048576.0, (int)rd32(m + 428) / 1048576.0, (int)rd32(m + 432) / 1048576.0, (int)rd32(m + 436) / 1048576.0,
            (int)rd32(m + 464) / 1048576.0, f(m + 452), f(m + 456), f(m + 460));
}
