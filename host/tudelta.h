// The title update's program from the disc's own. Title update 1 changes one function (a handle leak in the DLC offer list: NOTES.md, "What the
// title update changes"); everything else in it is the same code and data at moved addresses. The recompiled code was made from the updated
// program, so setup rebuilds that program's exact layout from the player's default.xex: each run of words says where it sits in the disc's
// program, and the addresses inside it are carried through the same map. The result is checked against the updated program's SHA-256.
// Made by tools\tudelta_make.cpp. Both sides: XEX header + flat image.
#pragma once
#include <cstdint>
#include <cstring>
#include <vector>

namespace tudelta {

struct Run { uint32_t to, from, words; };                                  // to: word offset; from: byte offset (~0: new words; not a multiple of 4: plain bytes, no addresses)
constexpr uint32_t kMagic = 0x31445554, kBase = 0x82000000u;
inline uint32_t be(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return _byteswap_ulong(v); }
inline void put(uint8_t* p, uint32_t v) { v = _byteswap_ulong(v); memcpy(p, &v, 4); }

// source word offset -> target word offset, from the runs
struct Map {
    std::vector<uint32_t> to;
    Map(const std::vector<Run>& runs, uint32_t srcWords) : to(srcWords, ~0u) {
        for (const Run& r : runs) if (!(r.from & 3)) for (uint32_t i = 0, f = r.from / 4; i < r.words && f + i < srcWords; i++) if (to[f + i] == ~0u) to[f + i] = r.to + i;
    }
};
// What a source word becomes at its new place: a branch's displacement and a pointer into the image follow the map.
inline uint32_t carry(uint32_t w, uint32_t from, uint32_t toAt, const Map& m, uint32_t hdrWords) {
    if ((w >> 26) == 18 && !(w & 2)) {
        const int32_t d = (int32_t)(w << 6) >> 6; const uint32_t t = from + (d >> 2);
        if (t < m.to.size() && m.to[t] != ~0u) return (w & 0xFC000003u) | (((m.to[t] - toAt) << 2) & 0x03FFFFFCu);
    } else if (w >= kBase && ((w - kBase) >> 2) + hdrWords < m.to.size()) {
        const uint32_t t = ((w - kBase) >> 2) + hdrWords;
        if (m.to[t] != ~0u) return ((m.to[t] - hdrWords) << 2) + kBase + (w & 3);
    }
    return w;
}
inline uint32_t source(const uint8_t* src, const Run& r, uint32_t i, const Map& m, uint32_t hdrWords) {
    if (r.from == ~0u) return 0;
    const uint32_t w = be(src + r.from + (size_t)i * 4);
    return r.from & 3 ? w : carry(w, r.from / 4 + i, r.to + i, m, hdrWords);
}
// data: magic, header words, target words, run count, runs, then one correction word (target - carried) per target word
inline bool apply(const std::vector<uint8_t>& src, const std::vector<uint8_t>& data, std::vector<uint8_t>& out) {
    if (data.size() < 16) return false;
    uint32_t h[4]; memcpy(h, data.data(), 16);
    const size_t need = 16 + (size_t)h[3] * sizeof(Run) + (size_t)h[2] * 4;
    if (h[0] != kMagic || data.size() != need || h[2] > (64u << 20)) return false;
    std::vector<Run> runs(h[3]); memcpy(runs.data(), data.data() + 16, runs.size() * sizeof(Run));
    const uint8_t* fix = data.data() + 16 + runs.size() * sizeof(Run);
    const uint32_t sw = (uint32_t)(src.size() / 4);
    const Map m(runs, sw);
    out.assign((size_t)h[2] * 4, 0);
    for (const Run& r : runs) {
        if ((uint64_t)r.to + r.words > h[2] || (r.from != ~0u && (uint64_t)r.from + (uint64_t)r.words * 4 > src.size())) return false;
        for (uint32_t i = 0; i < r.words; i++) {
            uint32_t c; memcpy(&c, fix + (size_t)(r.to + i) * 4, 4);
            const uint32_t w = source(src.data(), r, i, m, h[1]);
            put(&out[(size_t)(r.to + i) * 4], w + c);
        }
    }
    return true;
}

}  // namespace tudelta
