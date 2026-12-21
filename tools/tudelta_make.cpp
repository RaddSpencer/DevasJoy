// Makes host\tudelta.lzms (see host\tudelta.h): tudelta_make <private\default.xex> <private\default_patched.xex> <out>. Built and run by tools\tudelta_make.cmd.
#include <windows.h>
#include <compressapi.h>
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <unordered_map>
#include "../host/tudelta.h"
#include "../thirdparty/xexpatch/xex_patcher.h"
using namespace tudelta;
static std::vector<uint8_t> rd(const char* p) { std::ifstream f(p, std::ios::binary); return { std::istreambuf_iterator<char>(f), {} }; }
static uint32_t shape(uint32_t w) {                                         // a word without what moving changes in it
    const uint32_t op = w >> 26;
    if (op == 18) return w & 0xFC000003u;
    if (op == 14 || op == 15 || op == 24 || (op >= 32 && op < 56)) return w & 0xFFFF0000u;
    if (w >= 0x82000000u && w < 0x83400000u) return 0x82000000u;
    return w;
}
int main(int c, char** v) {
    if (c != 4) return 1;
    std::vector<uint8_t> a, b = rd(v[2]); const auto x = rd(v[1]);
    if (XexPatcher::unpack(x.data(), x.size(), a) != XexPatcher::Result::Success) { puts("cannot unpack the base"); return 1; }
    const uint32_t na = (uint32_t)a.size() / 4, nb = (uint32_t)b.size() / 4, hdr = be(&x[8]) / 4;
    std::vector<uint32_t> A(na), B(nb), SA(na), SB(nb);
    for (uint32_t i = 0; i < na; i++) SA[i] = shape(A[i] = be(&a[i * 4ull]));
    for (uint32_t i = 0; i < nb; i++) SB[i] = shape(B[i] = be(&b[i * 4ull]));
    const uint32_t K = 8;
    auto key = [&](const std::vector<uint32_t>& s, uint32_t i) { uint64_t h = 1469598103934665603ull; for (uint32_t k = 0; k < K; k++) h = (h ^ s[i + k]) * 1099511628211ull; return h; };
    std::unordered_multimap<uint64_t, uint32_t> idx; idx.reserve(na * 2);
    { std::unordered_map<uint64_t, int> n; for (uint32_t i = 0; i + K <= na; i++) { const uint64_t k = key(SA, i); if (n[k]++ < 24) idx.emplace(k, i); } }
    auto raw = [](const uint8_t* p) { uint64_t x, y; memcpy(&x, p, 8); memcpy(&y, p + 8, 8); return (x * 0x9E3779B97F4A7C15ull) ^ (y * 0xC2B2AE3D27D4EB4Full); };
    std::unordered_multimap<uint64_t, uint32_t> bytes; { std::unordered_map<uint64_t, int> n; for (size_t i = a.size() - (2u << 20); i + 16 <= a.size(); i++) if (i & 3) { const uint64_t k = raw(&a[i]); if (n[k]++ < 4) bytes.emplace(k, (uint32_t)i); } }
    auto len = [&](uint32_t s, uint32_t t) { uint32_t n = 0; while (s + n < na && t + n < nb && SA[s + n] == SB[t + n]) n++; return n; };
    std::vector<Run> runs; auto add = [&](uint32_t to, uint32_t from) {
        if (!runs.empty()) { Run& r = runs.back(); if (r.to + r.words == to && (from == ~0u ? r.from == ~0u : r.from != ~0u && r.from + r.words * 4 == from)) { r.words++; return; } }
        runs.push_back({ to, from, 1 }); };
    int64_t d = 0;                                                          // current source - target
    for (uint32_t t = 0; t < nb;) {
        const int64_t s = t + d;
        if (s >= 0 && s < na && SA[s] == SB[t]) { add(t, (uint32_t)s * 4); t++; continue; }
        const uint32_t ahead = s >= 0 && s + 4 < na && t + 4 < nb ? len((uint32_t)s + 1, t + 1) : 0;    // a changed word inside a run
        uint32_t best = 0, at = 0;
        if (t + K <= nb) { auto r = idx.equal_range(key(SB, t)); for (auto i = r.first; i != r.second; ++i) { const uint32_t n = len(i->second, t); if (n > best) { best = n; at = i->second; } } }
        if (best >= K && best > ahead) { d = (int64_t)at - t; continue; }
        if (ahead || (s >= 0 && s < na && t + K > nb)) { add(t, (uint32_t)s * 4); t++; continue; }
        {   // plain data that moved by a few bytes (the title's resource: pictures and texts)
            uint32_t n = 0, from = 0;
            if (t + 4 <= nb) { auto r = bytes.equal_range(raw(&b[t * 4ull])); for (auto i = r.first; i != r.second; ++i) { uint32_t k = 0; while (i->second + k * 4ull + 4 <= a.size() && t + k < nb && !memcmp(&a[i->second + k * 4ull], &b[(t + k) * 4ull], 4)) k++; if (k > n) { n = k; from = i->second; } } }
            if (n >= 4) { for (uint32_t k = 0; k < n; k++) add(t + k, from + k * 4); t += n; continue; }
        }
        add(t, ~0u); t++;
    }
    const Map m(runs, na);
    std::vector<uint8_t> out(16 + runs.size() * sizeof(Run) + nb * 4ull);
    const uint32_t h[4] = { kMagic, hdr, nb, (uint32_t)runs.size() }; memcpy(out.data(), h, 16); memcpy(&out[16], runs.data(), runs.size() * sizeof(Run));
    uint8_t* fix = &out[16 + runs.size() * sizeof(Run)]; uint32_t nz = 0, fresh = 0;
    for (const Run& r : runs) for (uint32_t i = 0; i < r.words; i++) {
        const uint32_t w = source(a.data(), r, i, m, hdr), q = B[r.to + i] - w; memcpy(fix + (r.to + i) * 4ull, &q, 4);
        if (q) { nz++; if (r.from == ~0u) fresh++; } }
    std::vector<uint8_t> chk; const bool ok = apply(a, out, chk) && chk == b;
    COMPRESSOR_HANDLE ch; CreateCompressor(COMPRESS_ALGORITHM_LZMS, nullptr, &ch); SIZE_T z = 0;
    std::vector<uint8_t> zb(out.size() + 65536); Compress(ch, out.data(), out.size(), zb.data(), zb.size(), &z); CloseCompressor(ch);
    printf("runs %zu, corrected words %u (%u with no source), packed %zu bytes, round trip %s\n", runs.size(), nz, fresh, (size_t)z, ok ? "exact" : "WRONG");
    if (!ok) return 1;
    std::ofstream(v[3], std::ios::binary).write((const char*)zb.data(), z);
    return 0;
}
