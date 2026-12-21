// asura.ini: the settings shared by the in-game Options overlay (options.cpp) and the launcher (launcher.cpp), so the two always read and
// write the same keys. Header-only, so asura_launcher.exe builds without the recompiled game code.
// Keys (see save() for the comments written into the file):
//   resscale, outres, fps, pulldown, vsync, gamma, aa, msaa, texfilter, buttons, showfps, skipintro, invincible, qteskip  (as in options.cpp)
//   volmusic, volvoice, volsfx, burststart: set in the launcher only
//   language = auto | english | japanese | french | german | italian | spanish
//     The language the console reports to the game (XGetLanguage, ExGetXConfigSetting 3/9). The World release holds all six: English and
//     Japanese with their own voices, French / German / Italian / Spanish as text and subtitles over the English voices. A language whose
//     files (BCGame\CookedXbox360\Coalesced_<suffix>.bin) aren't in the player's copy isn't offered and falls back to English.
//     auto follows the Windows display language when the game has it, otherwise English. Read at launch.
#pragma once
#include <windows.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace asura_ini {

struct Settings {
    int resscale = 0, vsync = 0, gamma = 100, showfps = 0, fps = 30, pulldown = 0, invincible = 0, qteskip = 0, aa = 0, msaa = 0, texfilter = 0, buttons = 0, outres = 0, skipintro = 0;
    int volmusic = 100, volvoice = 100, volsfx = 100, burststart = 0;
    std::string language = "auto";
};

struct Language { const char* key; const wchar_t* name; const char* suffix; int xlang; const wchar_t* note; };
// Xbox 360 language values: 1 English, 2 Japanese, 3 German, 4 French, 5 Spanish, 6 Italian.
inline const std::vector<Language>& languages() {
    static const std::vector<Language> l = {
        { "english",  L"English",              "INT", 1, L"English voices and text" },
        { "japanese", L"Japanese (日本語)",     "JPN", 2, L"Japanese voices and text" },
        { "french",   L"French (Français)",    "FRA", 4, L"French text and subtitles, English voices" },
        { "german",   L"German (Deutsch)",     "DEU", 3, L"German text and subtitles, English voices" },
        { "italian",  L"Italian (Italiano)",   "ITA", 6, L"Italian text and subtitles, English voices" },
        { "spanish",  L"Spanish (Español)",    "ESN", 5, L"Spanish text and subtitles, English voices" },
    };
    return l;
}
inline const Language* find_language(const std::string& key) {
    for (const Language& l : languages()) if (key == l.key) return &l;
    return nullptr;
}
// Whether the player's copy (unpacked under root) holds this language. English is always there.
inline bool language_available(const std::string& root, const Language& l) {
    if (!strcmp(l.suffix, "INT")) return true;
    const std::string p = root + "\\game\\disc\\BCGame\\CookedXbox360\\Coalesced_" + l.suffix + ".bin";
    return GetFileAttributesA(p.c_str()) != INVALID_FILE_ATTRIBUTES;
}
// The language the Windows display language asks for, if the game has it.
inline const Language* windows_language() {
    switch (PRIMARYLANGID(GetUserDefaultUILanguage())) {
        case LANG_JAPANESE: return find_language("japanese");
        case LANG_FRENCH: return find_language("french");
        case LANG_GERMAN: return find_language("german");
        case LANG_ITALIAN: return find_language("italian");
        case LANG_SPANISH: return find_language("spanish");
        default: return find_language("english");
    }
}
// The language to run in: the key (or "auto"), resolved against what the player's copy holds.
inline const Language& resolve_language(const std::string& root, const std::string& key) {
    const Language* l = key == "auto" ? windows_language() : find_language(key);
    if (!l || !language_available(root, *l)) l = find_language("english");
    return *l;
}

inline std::string path(const std::string& root) { return root + "\\asura.ini"; }

inline void load(const std::string& root, Settings& s) {
    FILE* f = fopen(path(root).c_str(), "r");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof line, f)) {
        int v; char word[64];
        if (sscanf(line, " resscale = %d", &v) == 1) s.resscale = std::clamp(v, 0, 4);
        else if (sscanf(line, " vsync = %d", &v) == 1) s.vsync = std::clamp(v, 0, 2);
        else if (sscanf(line, " gamma = %d", &v) == 1) s.gamma = std::clamp(v, 50, 150);
        else if (sscanf(line, " showfps = %d", &v) == 1) s.showfps = v ? 1 : 0;
        else if (sscanf(line, " fps = %d", &v) == 1) s.fps = v >= 60 ? 60 : 30;   // 24 is no longer offered: an old ini's 24 runs at 30
        else if (sscanf(line, " pulldown = %d", &v) == 1) s.pulldown = v ? 1 : 0;
        else if (sscanf(line, " invincible = %d", &v) == 1) s.invincible = v ? 1 : 0;
        else if (sscanf(line, " qteskip = %d", &v) == 1) s.qteskip = v ? 1 : 0;
        else if (sscanf(line, " burststart = %d", &v) == 1) s.burststart = std::clamp(v, 0, 99);
        else if (sscanf(line, " volmusic = %d", &v) == 1) s.volmusic = std::clamp(v, 0, 100);
        else if (sscanf(line, " volvoice = %d", &v) == 1) s.volvoice = std::clamp(v, 0, 100);
        else if (sscanf(line, " volsfx = %d", &v) == 1) s.volsfx = std::clamp(v, 0, 100);
        else if (sscanf(line, " aa = %d", &v) == 1) s.aa = std::clamp(v, 0, 2);
        else if (sscanf(line, " msaa = %d", &v) == 1) s.msaa = v >= 8 ? 8 : v >= 4 ? 4 : v >= 2 ? 2 : 0;
        else if (sscanf(line, " texfilter = %d", &v) == 1) s.texfilter = std::clamp(v, 0, 6);
        else if (sscanf(line, " buttons = %d", &v) == 1) s.buttons = (v == 2 || v == 3) ? v : 0;
        else if (sscanf(line, " skipintro = %d", &v) == 1) s.skipintro = v ? 1 : 0;
        else if (sscanf(line, " outres = %d", &v) == 1) s.outres = (v == 720 || v == 1080 || v == 1440 || v == 2160) ? v : 0;
        else if (sscanf(line, " language = %63s", word) == 1) {
            std::string w = word; for (char& c : w) c = (char)tolower((unsigned char)c);
            s.language = (w == "auto" || find_language(w)) ? w : "auto";
        }
    }
    fclose(f);
}

inline bool save(const std::string& root, const Settings& s) {
    FILE* f = fopen(path(root).c_str(), "w");
    if (!f) return false;
    fprintf(f, "; Asura's Wrath recomp settings (written by the launcher and the in-game Options menu)\n");
    fprintf(f, "; language: auto (the Windows display language if the game has it), english, japanese, french, german, italian or spanish (applies at the next start)\n");
    fprintf(f, "language = %s\n", s.language.c_str());
    fprintf(f, "; resscale: 0 = auto, 1-4 = internal resolution as a multiple of 1280x720 (applies after a restart)\n");
    fprintf(f, "resscale = %d\n", s.resscale);
    fprintf(f, "; vsync: 0 = off, 1 = on, 2 = on for FreeSync / G-Sync displays (even frame pacing; applies after a restart)\n");
    fprintf(f, "vsync = %d\n", s.vsync);
    fprintf(f, "; gamma: 50-150 percent, 100 = unchanged, lower = darker\n");
    fprintf(f, "gamma = %d\n", s.gamma);
    fprintf(f, "; showfps: 1 = frames per second in the top-left corner\n");
    fprintf(f, "showfps = %d\n", s.showfps);
    fprintf(f, "; fps: 30 (as on the console) or 60 (applies after a restart)\n");
    fprintf(f, "fps = %d\n", s.fps);
    fprintf(f, "; pulldown (24 fps only): 0 = for G-Sync / FreeSync displays (tears without one), 1 = 2:3 pulldown on a 60 Hz display\n");
    fprintf(f, "pulldown = %d\n", s.pulldown);
    fprintf(f, "; Story Mode: invincible = 1, the player takes no damage; qteskip = 1, QTEs succeed by themselves (BURST stays with the player)\n");
    fprintf(f, "invincible = %d\n", s.invincible);
    fprintf(f, "qteskip = %d\n", s.qteskip);
    fprintf(f, "; burststart: 0-99 percent, how full the Burst gauge is when a gameplay section begins (0 = as the game has it; applies at the next start)\n");
    fprintf(f, "burststart = %d\n", s.burststart);
    fprintf(f, "; volmusic, volvoice, volsfx: volume of the music, the voices, and everything else, 0-100 percent of the game's own (applies at the next start)\n");
    fprintf(f, "volmusic = %d\nvolvoice = %d\nvolsfx = %d\n", s.volmusic, s.volvoice, s.volsfx);
    fprintf(f, "; aa: anti-aliasing, 0 = off, 1 = FXAA, 2 = FXAA high\n");
    fprintf(f, "aa = %d\n", s.aa);
    fprintf(f, "; msaa: multisample anti-aliasing of 3D edges, 0 = off, 2, 4 or 8 samples (applies after a restart)\n");
    fprintf(f, "msaa = %d\n", s.msaa);
    fprintf(f, "; texfilter: 0 = as the game sets it, 1 = bilinear, 2 = trilinear, 3-6 = anisotropic 2x, 4x, 8x, 16x\n");
    fprintf(f, "texfilter = %d\n", s.texfilter);
    fprintf(f, "; buttons: button prompts, 0 = Xbox (as the game draws them), 2 = PlayStation, 3 = Switch\n");
    fprintf(f, "buttons = %d\n", s.buttons);
    fprintf(f, "; outres: output resolution in fullscreen, 0 = the display's own, or 720 / 1080 / 1440 / 2160 (the display scales it up)\n");
    fprintf(f, "outres = %d\n", s.outres);
    fprintf(f, "; skipintro: 1 = skip the splash screens (autosave notice and logos) when the game starts\n");
    fprintf(f, "skipintro = %d\n", s.skipintro);
    fclose(f);
    return true;
}

}  // namespace asura_ini
