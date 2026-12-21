// asura_launcher.exe: a small window before the game. Every setting of the in-game Options overlay, the sound volumes, the Burst gauge's start, the language the game runs in, and buttons to
// play (optionally with a log) or open setup. Settings are asura.ini (settings_ini.h), the same file the overlay reads and writes, saved on each change.
// Its own program, like asura_setup.exe: it builds without the recompiled code and starts asura.exe from its own folder.
#define NOMINMAX
#include "settings_ini.h"
#include "version.h"
#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <string>
#include <thread>
#include <vector>
#pragma comment(lib, "comctl32.lib")
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

namespace {

const wchar_t kTitle[] = L"Deva's Joy Launcher";
const wchar_t kSubtitle[] = L"A native recompilation of Asura's Wrath for Xbox 360";

// The folder holding game\disc: next to the exe, or up to three levels above it (host\build in development); else the exe's own folder.
std::string g_root, g_exeDir;
void find_root() {
    char p[MAX_PATH]; GetModuleFileNameA(nullptr, p, MAX_PATH);
    std::string d = p; d = d.substr(0, d.find_last_of('\\'));
    g_exeDir = d;
    if (const char* e = getenv("ASURA_ROOT")) { g_root = e; return; }
    if (const char* e = getenv("RECOMPLAUNCHER_DATA")) if (*e) {             // as kfile.cpp's data_root()
        g_root = e; for (char& c : g_root) if (c == '/') c = '\\';
        while (g_root.size() > 3 && g_root.back() == '\\') g_root.pop_back();
        CreateDirectoryA(g_root.c_str(), nullptr);
        return;
    }
    for (int up = 0; up < 4; up++) {
        if (GetFileAttributesA((d + "\\game\\disc").c_str()) != INVALID_FILE_ATTRIBUTES) { g_root = d; return; }
        d = d.substr(0, d.find_last_of('\\'));
    }
    g_root = g_exeDir;
}
// Set up when setup has made the patched executable and the image (what asura.exe itself checks, main.cpp).
bool game_ready() {
    WIN32_FILE_ATTRIBUTE_DATA a{};
    return GetFileAttributesExA((g_root + "\\private\\image.bin").c_str(), GetFileExInfoStandard, &a) && (a.nFileSizeLow | a.nFileSizeHigh) &&
           GetFileAttributesA((g_root + "\\private\\default_patched.xex").c_str()) != INVALID_FILE_ATTRIBUTES;
}

enum Id {
    idLanguage = 100, idRes, idOut, idRate, idVsync, idGamma, idAA, idMsaa, idTex, idButtons,
    idShowFps, idSkip, idInvincible, idQte, idLog, idPlay = 1, idClose = 2, idSetup = 300, idFolder,
    idVolMusic = 200, idVolVoice, idVolSfx, idBurst,   // sliders
};

struct Ui {
    HWND wnd = nullptr;
    HFONT font = nullptr, bold = nullptr, big = nullptr;
    int dpi = 96;
    HWND subtitle = nullptr, status = nullptr, langNote = nullptr, hint = nullptr;
    HBITMAP logo = nullptr; int logoW = 0, logoH = 0;  // premultiplied BGRA, already at its size on screen
    HWND combo[16] = {};                         // by Id - idLanguage
    HWND check[16] = {};
    HWND slider[4] = {}, value[4] = {};          // by Id - idVolMusic, and the number beside each
    std::vector<HWND> labels, heads;
    HWND play = nullptr, close = nullptr, setup = nullptr, folder = nullptr;
    std::vector<std::string> langKeys;           // combo index -> ini value
    asura_ini::Settings s;
    bool ready = false;
} g;

int px(int v) { return MulDiv(v, g.dpi, 96); }

HWND child(const wchar_t* cls, const wchar_t* text, DWORD style, int id, DWORD ex = 0) {
    HWND h = CreateWindowExW(ex, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, g.wnd, (HMENU)(INT_PTR)id, GetModuleHandleW(nullptr), nullptr);
    SendMessageW(h, WM_SETFONT, (WPARAM)g.font, TRUE);
    return h;
}

// The logo (resource 1, a PNG with alpha) decoded and scaled once to the given height, kept as a premultiplied DIB for AlphaBlend.
void load_logo(int height) {
    using Microsoft::WRL::ComPtr;
    HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(1), MAKEINTRESOURCEW(10));   // RT_RCDATA
    HGLOBAL rg = r ? LoadResource(nullptr, r) : nullptr;
    const BYTE* data = rg ? (const BYTE*)LockResource(rg) : nullptr;
    if (!data) return;
    ComPtr<IWICImagingFactory> f; ComPtr<IWICStream> st; ComPtr<IWICBitmapDecoder> dec; ComPtr<IWICBitmapFrameDecode> fr;
    ComPtr<IWICBitmapScaler> sc; ComPtr<IWICFormatConverter> cv;
    UINT w0 = 0, h0 = 0;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f))) ||
        FAILED(f->CreateStream(&st)) || FAILED(st->InitializeFromMemory((BYTE*)data, SizeofResource(nullptr, r))) ||
        FAILED(f->CreateDecoderFromStream(st.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &dec)) || FAILED(dec->GetFrame(0, &fr)) ||
        FAILED(fr->GetSize(&w0, &h0)) || !h0) return;
    const int w = MulDiv(height, (int)w0, (int)h0);
    if (FAILED(f->CreateBitmapScaler(&sc)) || FAILED(sc->Initialize(fr.Get(), w, height, WICBitmapInterpolationModeHighQualityCubic)) ||
        FAILED(f->CreateFormatConverter(&cv)) ||
        FAILED(cv->Initialize(sc.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))) return;
    BITMAPINFO bi{}; bi.bmiHeader.biSize = sizeof(bi.bmiHeader); bi.bmiHeader.biWidth = w; bi.bmiHeader.biHeight = -height;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HBITMAP b = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!b) return;
    if (FAILED(cv->CopyPixels(nullptr, w * 4, w * 4 * height, (BYTE*)bits))) { DeleteObject(b); return; }
    g.logo = b; g.logoW = w; g.logoH = height;
}
int logo_top() { return px(14); }

int auto_scale() {                                    // as options.cpp: the smallest multiple of 1280x720 covering the output
    if (g.s.outres > 0) return std::clamp((g.s.outres + 719) / 720, 1, 4);
    DEVMODEW dm{}; dm.dmSize = sizeof(dm);
    int s = 1;
    if (EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm)) s = (int)std::max((dm.dmPelsWidth + 1279) / 1280, (dm.dmPelsHeight + 719) / 720);
    return std::clamp(s, 1, 4);
}

void fill(HWND c, const std::vector<std::wstring>& items, int sel) {
    SendMessageW(c, CB_RESETCONTENT, 0, 0);
    for (const auto& i : items) SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)i.c_str());
    SendMessageW(c, CB_SETCURSEL, sel, 0);
}
int sel(int id) { return (int)SendMessageW(g.combo[id - idLanguage], CB_GETCURSEL, 0, 0); }
bool checked(int id) { return SendMessageW(g.check[id - idLanguage], BM_GETCHECK, 0, 0) == BST_CHECKED; }
void set_check(int id, bool on) { SendMessageW(g.check[id - idLanguage], BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED, 0); }

void show_value(int id) {
    const int v = (int)SendMessageW(g.slider[id - idVolMusic], TBM_GETPOS, 0, 0);
    SetWindowTextW(g.value[id - idVolMusic], id == idBurst && v == 0 ? L"Off" : (std::to_wstring(v) + L"%").c_str());
}
void set_slider(int id, int v) { SendMessageW(g.slider[id - idVolMusic], TBM_SETPOS, TRUE, v); show_value(id); }
int slider(int id) { return (int)SendMessageW(g.slider[id - idVolMusic], TBM_GETPOS, 0, 0); }

// Settings -> controls
void show_settings() {
    const asura_ini::Settings& s = g.s;
    {   // Language: Auto (and what it means here), then the languages the player's copy holds
        g.langKeys.clear();
        std::vector<std::wstring> items;
        const asura_ini::Language& a = asura_ini::resolve_language(g_root, "auto");
        items.push_back(std::wstring(L"Automatic (") + a.name + L")"); g.langKeys.push_back("auto");
        int cur = 0;
        for (const auto& l : asura_ini::languages()) {
            if (!asura_ini::language_available(g_root, l)) continue;
            if (s.language == l.key) cur = (int)items.size();
            items.push_back(l.name); g.langKeys.push_back(l.key);
        }
        fill(g.combo[idLanguage - idLanguage], items, cur);
    }
    {
        std::vector<std::wstring> items;
        const int a = auto_scale();
        items.push_back(L"Automatic (" + std::to_wstring(1280 * a) + L" x " + std::to_wstring(720 * a) + L")");
        for (int k = 1; k <= 4; k++) items.push_back(std::to_wstring(1280 * k) + L" x " + std::to_wstring(720 * k) + (k == 1 ? L" (as on the console)" : L""));
        fill(g.combo[idRes - idLanguage], items, s.resscale);
    }
    {
        static const int order[5] = { 0, 720, 1080, 1440, 2160 };
        int i = 0; while (i < 4 && order[i] != s.outres) i++;
        fill(g.combo[idOut - idLanguage], { L"The display's own", L"1280 x 720", L"1920 x 1080", L"2560 x 1440", L"3840 x 2160" }, i);
    }
    fill(g.combo[idRate - idLanguage], { L"30 fps (as on the console)", L"60 fps" }, s.fps == 60 ? 1 : 0);
    fill(g.combo[idVsync - idLanguage], { L"Off", L"On", L"On (FreeSync / G-Sync display)" }, std::clamp(s.vsync, 0, 2));
    {
        std::vector<std::wstring> items;
        for (int v = 50; v <= 150; v += 5) items.push_back(std::to_wstring(v) + L"%" + (v == 100 ? L" (as the game made it)" : v < 100 ? L" (darker)" : L" (brighter)"));
        fill(g.combo[idGamma - idLanguage], items, (std::clamp(s.gamma, 50, 150) - 50) / 5);
    }
    fill(g.combo[idAA - idLanguage], { L"Off", L"FXAA", L"FXAA (high)" }, s.aa);
    fill(g.combo[idMsaa - idLanguage], { L"Off", L"2x", L"4x", L"8x" }, s.msaa >= 8 ? 3 : s.msaa >= 4 ? 2 : s.msaa >= 2 ? 1 : 0);
    fill(g.combo[idTex - idLanguage], { L"As the game sets it", L"Bilinear", L"Trilinear", L"Anisotropic 2x", L"Anisotropic 4x", L"Anisotropic 8x", L"Anisotropic 16x" }, s.texfilter);
    fill(g.combo[idButtons - idLanguage], { L"Xbox", L"PlayStation", L"Switch" }, s.buttons == 2 ? 1 : s.buttons == 3 ? 2 : 0);
    set_check(idShowFps, s.showfps); set_check(idSkip, s.skipintro); set_check(idInvincible, s.invincible); set_check(idQte, s.qteskip);
    set_slider(idVolMusic, s.volmusic); set_slider(idVolVoice, s.volvoice); set_slider(idVolSfx, s.volsfx); set_slider(idBurst, s.burststart);
}

void show_language_note() {
    const int i = sel(idLanguage);
    const std::string key = i >= 0 && i < (int)g.langKeys.size() ? g.langKeys[i] : "auto";
    const asura_ini::Language& l = asura_ini::resolve_language(g_root, key);
    SetWindowTextW(g.langNote, l.note);
}

// controls -> Settings, saved at once
void read_controls() {
    asura_ini::Settings& s = g.s;
    const int li = sel(idLanguage);
    if (li >= 0 && li < (int)g.langKeys.size()) s.language = g.langKeys[li];
    s.resscale = std::max(0, sel(idRes));
    static const int order[5] = { 0, 720, 1080, 1440, 2160 };
    s.outres = order[std::clamp(sel(idOut), 0, 4)];
    s.fps = sel(idRate) == 1 ? 60 : 30;
    s.vsync = std::clamp(sel(idVsync), 0, 2);
    s.gamma = 50 + 5 * std::max(0, sel(idGamma));
    s.aa = std::clamp(sel(idAA), 0, 2);
    { static const int order[4] = { 0, 2, 4, 8 }; s.msaa = order[std::clamp(sel(idMsaa), 0, 3)]; }
    s.texfilter = std::clamp(sel(idTex), 0, 6);
    s.buttons = sel(idButtons) == 1 ? 2 : sel(idButtons) == 2 ? 3 : 0;
    s.showfps = checked(idShowFps); s.skipintro = checked(idSkip); s.invincible = checked(idInvincible); s.qteskip = checked(idQte);
    s.volmusic = slider(idVolMusic); s.volvoice = slider(idVolVoice); s.volsfx = slider(idVolSfx); s.burststart = slider(idBurst);
    if (!asura_ini::save(g_root, s))
        SetWindowTextW(g.hint, L"Could not write asura.ini: is the folder writable? (Not in Program Files.)");
}

void refresh_status() {
    g.ready = game_ready();
    SetWindowTextW(g.status, g.ready ? L"Game files: ready. Settings are saved as you change them (asura.ini); the in-game Options menu (Back / F1 on the title screen) has most of them."
                                     : L"Game files: not set up yet. Choose \"Set up game files...\" to give setup your own copy of the game.");
    EnableWindow(g.play, g.ready);
    SetWindowTextW(g.setup, g.ready ? L"Add DLC / setup..." : L"Set up game files...");
    SendMessageW(g.wnd, DM_SETDEFID, g.ready ? idPlay : idSetup, 0);
    show_settings();                                  // the languages on offer depend on the files
    show_language_note();
}

bool start(const std::wstring& exe, const std::wstring& args, bool wait) {
    std::wstring cmd = L"\"" + exe + L"\"" + (args.empty() ? L"" : L" " + args);
    STARTUPINFOW si{ sizeof(si) }; PROCESS_INFORMATION pi{};
    std::wstring dir = exe.substr(0, exe.find_last_of(L'\\'));
    if (!CreateProcessW(exe.c_str(), &cmd[0], nullptr, nullptr, FALSE, 0, nullptr, dir.c_str(), &si, &pi)) {
        MessageBoxW(g.wnd, (L"Could not start " + exe + L" (error " + std::to_wstring(GetLastError()) + L").").c_str(), kTitle, MB_OK | MB_ICONERROR);
        return false;
    }
    CloseHandle(pi.hThread);
    if (wait) {                                        // setup: hide meanwhile, then look at the files again
        ShowWindow(g.wnd, SW_HIDE);
        HANDLE p = pi.hProcess; HWND w = g.wnd;
        std::thread([p, w] { WaitForSingleObject(p, INFINITE); CloseHandle(p); PostMessageW(w, WM_APP + 1, 0, 0); }).detach();
    } else CloseHandle(pi.hProcess);
    return true;
}
std::wstring exe_path(const wchar_t* name) {
    wchar_t p[MAX_PATH]; GetModuleFileNameW(nullptr, p, MAX_PATH);
    std::wstring d = p; return d.substr(0, d.find_last_of(L'\\')) + L"\\" + name;
}

struct Row { int labelId; const wchar_t* label; int ctl; bool isCheck; };
const Row kLeft[] = {
    { 0, L"Display", 0, false },
    { 1, L"Internal resolution", idRes, false }, { 1, L"Output resolution (fullscreen)", idOut, false }, { 1, L"Frame rate", idRate, false },
    { 1, L"Vsync", idVsync, false }, { 1, L"Gamma", idGamma, false }, { 1, L"Anti-aliasing", idAA, false }, { 1, L"Multisampling (MSAA)", idMsaa, false },
    { 1, L"Texture filtering", idTex, false },
    { 0, L"Sound", 0, false },
    { 4, L"Music", idVolMusic, false }, { 4, L"Voices", idVolVoice, false }, { 4, L"Effects and everything else", idVolSfx, false },
};
const Row kRight[] = {
    { 0, L"Game", 0, false },
    { 1, L"Language", idLanguage, false }, { 2, nullptr, 0, false }, { 1, L"Button labels", idButtons, false },
    { 3, L"Show FPS", idShowFps, true }, { 3, L"Skip splash screens", idSkip, true },
    { 0, L"Story Mode", 0, false },
    { 3, L"Invincibility (no damage)", idInvincible, true }, { 3, L"Automatic QTEs (no prompts)", idQte, true },
    { 4, L"Burst gauge at start", idBurst, false },
};

void layout() {
    RECT rc; GetClientRect(g.wnd, &rc);
    const int W = rc.right, m = px(18), gap = px(24), colW = (W - 2 * m - gap) / 2, rowH = px(30), ctlH = px(24);
    int y0 = logo_top() + (g.logo ? g.logoH : 0) + px(4);           // the logo is painted centered above (WM_PAINT)
    MoveWindow(g.subtitle, m, y0, W - 2 * m, px(22), TRUE); y0 += px(32);
    MoveWindow(g.status, m, y0, W - 2 * m, px(36), TRUE);
    const int top = y0 + px(46);
    size_t li = 0, hi = 0;
    auto place = [&](const Row* rows, size_t n, int x, int labW) {
        int y = top;
        for (size_t i = 0; i < n; i++) {
            const Row& r = rows[i];
            if (r.labelId == 0) { if (i) y += px(8); MoveWindow(g.heads[hi++], x, y, colW, px(22), TRUE); y += px(26); continue; }
            if (r.labelId == 2) { MoveWindow(g.langNote, x + labW, y - px(4), colW - labW, px(20), TRUE); y += px(20); continue; }
            if (r.isCheck) { MoveWindow(g.check[r.ctl - idLanguage], x, y, colW, ctlH, TRUE); y += rowH; continue; }
            if (r.labelId == 4) {
                const int k = r.ctl - idVolMusic, lw = std::max(labW, px(140));
                MoveWindow(g.labels[li++], x, y + px(3), lw - px(4), px(20), TRUE);
                MoveWindow(g.slider[k], x + lw, y, colW - lw - px(48), ctlH, TRUE);
                MoveWindow(g.value[k], x + colW - px(44), y + px(3), px(44), px(20), TRUE);
                y += rowH; continue;
            }
            MoveWindow(g.labels[li++], x, y + px(3), labW - px(8), px(20), TRUE);
            MoveWindow(g.combo[r.ctl - idLanguage], x + labW, y, colW - labW, px(300), TRUE);
            y += rowH;
        }
    };
    place(kLeft, std::size(kLeft), m, px(190));
    place(kRight, std::size(kRight), m + colW + gap, px(110));
    const int by = rc.bottom - m - px(30), bw = px(110);
    MoveWindow(g.check[idLog - idLanguage], m, by - px(34), W - 2 * m, ctlH, TRUE);
    MoveWindow(g.hint, m, by - px(62), W - 2 * m, px(20), TRUE);
    MoveWindow(g.setup, m, by, px(150), px(30), TRUE);
    MoveWindow(g.folder, m + px(158), by, px(110), px(30), TRUE);
    MoveWindow(g.close, W - m - bw, by, bw, px(30), TRUE);
    MoveWindow(g.play, W - m - 2 * bw - px(8), by, bw, px(30), TRUE);
}

LRESULT CALLBACK wnd_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE: {
        g.wnd = h;
        NONCLIENTMETRICSW ncm{ sizeof(ncm) }; SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0, g.dpi);
        g.font = CreateFontIndirectW(&ncm.lfMessageFont);
        LOGFONTW lb = ncm.lfMessageFont; lb.lfWeight = FW_SEMIBOLD; g.bold = CreateFontIndirectW(&lb);
        LOGFONTW lg = lb; lg.lfHeight = lb.lfHeight * 8 / 5; g.big = CreateFontIndirectW(&lg);
        load_logo(px(104));
        g.subtitle = child(L"STATIC", kSubtitle, SS_CENTER | SS_NOPREFIX, -1); SendMessageW(g.subtitle, WM_SETFONT, (WPARAM)g.bold, TRUE);
        g.status = child(L"STATIC", L"", SS_LEFT | SS_NOPREFIX, -1);
        auto build = [&](const Row* rows, size_t n) {
            for (size_t i = 0; i < n; i++) {
                const Row& r = rows[i];
                if (r.labelId == 0) { HWND t = child(L"STATIC", r.label, SS_LEFT, -1); SendMessageW(t, WM_SETFONT, (WPARAM)g.bold, TRUE); g.heads.push_back(t); }
                else if (r.labelId == 2) { g.langNote = child(L"STATIC", L"", SS_LEFT | SS_NOPREFIX, -1); }
                else if (r.labelId == 4) {
                    const int k = r.ctl - idVolMusic, top = r.ctl == idBurst ? 99 : 100;
                    g.labels.push_back(child(L"STATIC", r.label, SS_LEFT, -1));
                    g.slider[k] = child(TRACKBAR_CLASSW, r.label, WS_TABSTOP | TBS_HORZ | TBS_NOTICKS, r.ctl);
                    SendMessageW(g.slider[k], TBM_SETRANGE, TRUE, MAKELPARAM(0, top)); SendMessageW(g.slider[k], TBM_SETPAGESIZE, 0, 10);
                    g.value[k] = child(L"STATIC", L"", SS_RIGHT, -1);
                }
                else if (r.isCheck) g.check[r.ctl - idLanguage] = child(L"BUTTON", r.label, WS_TABSTOP | BS_AUTOCHECKBOX, r.ctl);
                else { g.labels.push_back(child(L"STATIC", r.label, SS_LEFT, -1)); g.combo[r.ctl - idLanguage] = child(WC_COMBOBOXW, L"", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, r.ctl); }
            }
        };
        build(kLeft, std::size(kLeft)); build(kRight, std::size(kRight));
        g.hint = child(L"STATIC", L"Internal resolution, frame rate, MSAA, language, sound volumes and the Burst gauge take effect when the game starts.", SS_LEFT | SS_NOPREFIX, -1);
        g.check[idLog - idLanguage] = child(L"BUTTON", L"Record a log (logs folder), for reporting a problem", WS_TABSTOP | BS_AUTOCHECKBOX, idLog);
        g.setup = child(L"BUTTON", L"Set up game files...", WS_TABSTOP | BS_PUSHBUTTON, idSetup);
        g.folder = child(L"BUTTON", L"Open folder", WS_TABSTOP | BS_PUSHBUTTON, idFolder);
        g.play = child(L"BUTTON", L"Play", WS_TABSTOP | BS_DEFPUSHBUTTON, idPlay);
        g.close = child(L"BUTTON", L"Close", WS_TABSTOP | BS_PUSHBUTTON, idClose);
        asura_ini::load(g_root, g.s);
        refresh_status();
        layout();
        return 0;
    }
    case WM_SIZE: layout(); return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps);
        if (g.logo) {
            RECT rc; GetClientRect(h, &rc);
            HDC mem = CreateCompatibleDC(dc); HGDIOBJ old = SelectObject(mem, g.logo);
            const BLENDFUNCTION bf{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
            AlphaBlend(dc, (rc.right - g.logoW) / 2, logo_top(), g.logoW, g.logoH, mem, 0, 0, g.logoW, g.logoH, bf);
            SelectObject(mem, old); DeleteDC(mem);
        }
        EndPaint(h, &ps);
        return 0;
    }
    case WM_CTLCOLORSTATIC: {
        HDC dc = (HDC)wp;
        SetBkColor(dc, GetSysColor(COLOR_WINDOW));
        SetTextColor(dc, (HWND)lp == g.langNote || (HWND)lp == g.hint ? RGB(100, 100, 100) : (HWND)lp == g.status && !g.ready ? RGB(200, 30, 30) : GetSysColor(COLOR_WINDOWTEXT));
        return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
    }
    case WM_HSCROLL: {                                // a slider: the number follows it, saved when it is let go
        const int id = lp ? GetDlgCtrlID((HWND)lp) : 0;
        if (id < idVolMusic || id > idBurst) break;
        show_value(id);
        if (LOWORD(wp) != TB_THUMBTRACK) read_controls();
        return 0;
    }
    case WM_APP + 1: ShowWindow(h, SW_SHOW); SetForegroundWindow(h); refresh_status(); return 0;   // setup closed
    case WM_COMMAND: {
        const int id = LOWORD(wp), code = HIWORD(wp);
        if (id >= idLanguage && id <= idButtons && code == CBN_SELCHANGE) {
            read_controls();
            if (id == idLanguage) show_language_note();
            if (id == idOut) { const int r = sel(idRes); show_settings(); SendMessageW(g.combo[idRes - idLanguage], CB_SETCURSEL, r, 0); show_language_note(); }   // Automatic's size follows it
            return 0;
        }
        if (id >= idShowFps && id <= idQte && code == BN_CLICKED) { read_controls(); return 0; }
        if (id == idPlay) {
            if (!g.ready) return 0;
            read_controls();
            if (start(exe_path(L"asura.exe"), checked(idLog) ? L"--log" : L"", false)) DestroyWindow(h);
            return 0;
        }
        if (id == idSetup) { start(exe_path(L"asura_setup.exe"), L"", true); return 0; }
        if (id == idFolder) { ShellExecuteW(h, L"open", std::wstring(g_root.begin(), g_root.end()).c_str(), nullptr, nullptr, SW_SHOWNORMAL); return 0; }
        if (id == idClose) { DestroyWindow(h); return 0; }
        break;
    }
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    INITCOMMONCONTROLSEX icc{ sizeof(icc), ICC_STANDARD_CLASSES | ICC_BAR_CLASSES }; InitCommonControlsEx(&icc);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);   // WIC, for the logo
    find_root();
    g.dpi = (int)GetDpiForSystem();
    WNDCLASSW wc{}; wc.lpfnWndProc = wnd_proc; wc.hInstance = inst; wc.lpszClassName = L"AsuraLauncher";
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW); wc.hbrBackground = GetSysColorBrush(COLOR_WINDOW); wc.hIcon = LoadIcon(nullptr, IDI_APPLICATION);
    RegisterClassW(&wc);
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT r{ 0, 0, px(860), px(715) }; AdjustWindowRectExForDpi(&r, style, FALSE, 0, g.dpi);
    HWND h = CreateWindowExW(0, wc.lpszClassName, kTitle, style, CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, nullptr, nullptr, inst, nullptr);
    if (!h) return 1;
    ShowWindow(h, SW_SHOW);
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        if (IsDialogMessageW(h, &m)) continue;
        TranslateMessage(&m); DispatchMessageW(&m);
    }
    return 0;
}
