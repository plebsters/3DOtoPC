// tdort/cel_image.h - a cel picture as data: its format, extent, fingerprint
// and colours. Shared by the runtime (gfx.cpp: HD texture packs, dumping) and
// the converter (cel_extract.cpp: pictures read from a disc's files), so a
// picture read from a file and the same picture drawn by the game get the same
// name.
//
// A picture's name (its "base key") is a fingerprint of its pixel data and
// format only: the same picture drawn with a darker or tinted colour table
// (3D games shade walls with distance that way) keeps its name, and a pack's
// picture is shaded to match (see palette_scale). A picture drawn with
// different colours altogether (a red and a blue version of a sprite) gets its
// own name, the "full key": the base key with its colours.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace tdort::cel {

struct Format {
    uint32_t flags = 0, pre0 = 0, pre1 = 0;
    int bpp = 0;                  // 1, 2, 4, 6, 8 or 16; 0: not a picture
    bool packed = false, uncoded = false, lrform = false, rep8 = false;
    int skipx = 0, rows = 0, width = 0;
    uint32_t stride = 0;          // bytes a row (unpacked)
};

// flags: the CCB's; pre0 / pre1: the preamble words (pre1 unused when packed).
inline Format format(uint32_t flags, uint32_t pre0, uint32_t pre1) {
    static const int kBpp[8] = {0, 1, 2, 4, 6, 8, 16, 0};
    Format f;
    f.flags = flags; f.pre0 = pre0; f.pre1 = pre1;
    f.bpp = kBpp[pre0 & 7];
    f.packed = (flags & 0x00000200u) != 0;
    f.uncoded = (pre0 & 0x10u) && f.bpp >= 8;
    f.rep8 = (pre0 & 0x08u) != 0;
    f.rows = int((pre0 >> 6) & 0x3FF) + 1;
    f.skipx = int((pre0 >> 24) & 0xF);
    f.lrform = !f.packed && f.bpp == 16 && (pre1 & 0x800u);
    if (f.lrform) f.rows *= 2;
    f.width = int(pre1 & 0x7FF) + 1;
    f.stride = 4 * (f.bpp >= 8 ? ((pre1 >> 16) & 0x3FF) + 2 : ((pre1 >> 24) & 0xFF) + 2);
    return f;
}

// Up to 24 bits, big-endian, from bit position `bit` of p[0..len).
inline uint32_t bits(const uint8_t* p, size_t len, uint64_t bit, int n) {
    const size_t by = size_t(bit >> 3);
    if (by + 4 <= len) {
        const uint32_t w = (uint32_t(p[by]) << 24) | (uint32_t(p[by + 1]) << 16) | (uint32_t(p[by + 2]) << 8) | p[by + 3];
        return (w << (bit & 7)) >> (32 - n);
    }
    uint32_t v = 0;
    for (int i = 0; i < n; ++i) {
        const uint64_t b = bit + uint64_t(i);
        const size_t k = size_t(b >> 3);
        v = (v << 1) | (k < len ? (p[k] >> (7 - (b & 7))) & 1u : 0u);
    }
    return v;
}

inline uint32_t be32(const uint8_t* p) { return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3]; }

// How many bytes the picture's data takes from p (the cel's source pointer,
// after any preamble), and its width in pixels (packed rows: the widest).
struct Extent { size_t bytes = 0; int w = 1; bool ok = false; };
inline Extent extent(const Format& f, const uint8_t* p, size_t avail) {
    Extent e;
    if (!f.bpp) return e;
    if (f.packed) {
        size_t ra = 0;
        for (int r = 0; r < f.rows; ++r) {
            if (ra + 4 > avail) return e;
            const uint32_t hdr = be32(p + ra);
            const uint32_t off = f.bpp >= 8 ? ((hdr >> 16) & 0x3FF) : (hdr >> 24);
            const size_t nx = ra + size_t(off + 2) * 4;
            uint64_t bit = uint64_t(ra) * 8 + (f.bpp >= 8 ? 16 : 8);
            const uint64_t end = uint64_t(std::min(nx, avail)) * 8;
            int col = 0;
            while (bit + 2 <= end && col < 2048) {
                const uint32_t type = bits(p, avail, bit, 2); bit += 2;
                if (type == 0) break;
                const int count = int(bits(p, avail, bit, 6)) + 1; bit += 6;
                col += count;
                if (type == 1) bit += uint64_t(count) * uint64_t(f.bpp);
                else if (type == 3) bit += uint64_t(f.bpp);
            }
            if (col - f.skipx > e.w) e.w = col - f.skipx;
            ra = nx;
        }
        e.bytes = ra;
    } else {
        e.bytes = size_t(f.lrform ? f.rows / 2 : f.rows) * f.stride;
        e.w = f.width - f.skipx > 1 ? f.width - f.skipx : 1;
    }
    e.ok = e.bytes <= avail && e.bytes > 0;
    return e;
}

inline uint64_t fnv_mix(uint64_t h, uint32_t v) {
    for (int k = 0; k < 4; ++k) { h ^= (v >> (k * 8)) & 0xFF; h *= 1099511628211ull; }
    return h;
}

// The picture's name: its pixel data and format.
inline uint64_t base_key(const Format& f, const uint8_t* p, const Extent& e) {
    uint64_t h = 1469598103934665603ull;
    h = fnv_mix(h, uint32_t(f.bpp) | (f.packed ? 0x100u : 0) | (f.uncoded ? 0x200u : 0) | (f.lrform ? 0x400u : 0) |
                   (uint32_t(f.skipx) << 16));
    h = fnv_mix(h, uint32_t(f.rows)); h = fnv_mix(h, uint32_t(e.w));
    for (size_t i = 0; i < e.bytes; ++i) { h ^= p[i]; h *= 1099511628211ull; }
    return h;
}

// A fingerprint of each row's data (packed: from the row's header to the next
// row; unpacked: one stride), with the format. A game that draws only some
// rows of a picture (Escape from Monster Manor's partly hidden walls) draws a
// run of these rows: the replacement is found by them (hd_textures.h).
inline std::vector<uint64_t> row_keys(const Format& f, const uint8_t* p, const Extent& e) {
    std::vector<uint64_t> out;
    if (!e.ok) return out;
    const uint32_t fmt = uint32_t(f.bpp) | (f.packed ? 0x100u : 0) | (f.uncoded ? 0x200u : 0) | (f.lrform ? 0x400u : 0) |
                         (uint32_t(f.skipx) << 16);
    size_t ra = 0;
    const int n = f.lrform ? f.rows / 2 : f.rows;
    for (int r = 0; r < n && ra < e.bytes; ++r) {
        size_t nx;
        if (f.packed) {
            const uint32_t hdr = be32(p + ra);
            nx = ra + size_t((f.bpp >= 8 ? ((hdr >> 16) & 0x3FF) : (hdr >> 24)) + 2) * 4;
        } else nx = ra + f.stride;
        if (nx > e.bytes) break;
        uint64_t h = fnv_mix(1469598103934665603ull, fmt);
        for (size_t i = ra; i < nx; ++i) { h ^= p[i]; h *= 1099511628211ull; }
        out.push_back(h);
        ra = nx;
    }
    return out;
}

// The picture's colours: colour[v] for each value v a pixel can have (coded
// pixels; 0 entries for uncoded ones), from the CCB's colour table (PLUT) and,
// for 1-4 bits a pixel, its PLUTA field.
inline int palette(const Format& f, const uint16_t plut[32], uint16_t out[32]) {
    if (!f.bpp || f.uncoded) return 0;
    if (f.bpp <= 4) {
        const uint32_t mask = (1u << f.bpp) - 1;
        const uint32_t hi = ((f.flags & 0xF) << 1) & 0x1E & ~mask;
        for (uint32_t v = 0; v <= mask; ++v) out[v] = plut[(hi | v) & 31];
        return int(mask + 1);
    }
    for (int v = 0; v < 32; ++v) out[v] = plut[v];
    return 32;
}

// The name of the picture with these colours (a recoloured version).
inline uint64_t full_key(uint64_t base, const uint16_t* colours, int n) {
    uint64_t h = fnv_mix(base, 0xC010u);
    for (int i = 0; i < n; ++i) h = fnv_mix(h, colours[i] & 0x7FFFu);
    return h;
}

// When `now` is `ref` made uniformly darker, brighter or tinted (each channel
// scaled the same over all the colours, within a step of the 5-bit levels),
// the scale per channel, in 256ths; false when the colours differ otherwise.
inline bool palette_scale(const uint16_t* ref, const uint16_t* now, int n, uint16_t k[3]) {
    k[0] = k[1] = k[2] = 256;
    if (n <= 0) return true;
    for (int c = 0; c < 3; ++c) {
        const int sh = 10 - 5 * c;
        double sr = 0, sn = 0;
        for (int i = 0; i < n; ++i) { sr += (ref[i] >> sh) & 31; sn += (now[i] >> sh) & 31; }
        const double kc = sr > 0 ? sn / sr : (sn > 0 ? 8.0 : 1.0);
        for (int i = 0; i < n; ++i)
            if (std::fabs(double((now[i] >> sh) & 31) - kc * double((ref[i] >> sh) & 31)) > 1.5) return false;
        const double kk = kc * 256.0;
        k[c] = uint16_t(kk > 4096.0 ? 4096 : kk + 0.5);
    }
    return true;
}

// 0x7FFF 3DO colour to 0xFFRRGGBB.
inline uint32_t argb(uint16_t c) {
    const uint32_t r = (c >> 10) & 31, g = (c >> 5) & 31, b = c & 31;
    return 0xFF000000u | (((r << 3) | (r >> 2)) << 16) | (((g << 3) | (g >> 2)) << 8) | ((b << 3) | (b >> 2));
}

// The picture as the console shows its pixels: e.w x f.rows, 0xAARRGGBB, with
// transparent pixels 0. (The display's bit tricks for the frame buffer's top
// and bottom bits are left out: they don't change the picture.)
inline void decode(const Format& f, const uint8_t* p, size_t avail, const Extent& e, const uint16_t plut[32],
                   std::vector<uint32_t>& out) {
    out.assign(size_t(e.w) * size_t(f.rows), 0u);
    if (!e.ok) return;
    uint16_t pal[32];
    palette(f, plut, pal);
    const bool bgnd = (f.flags & 0x20u) != 0;
    auto colour = [&](uint32_t raw) -> uint16_t {
        if (f.uncoded && f.bpp == 16) return uint16_t(raw & 0x7FFF);
        if (f.uncoded && f.bpp == 8) {
            const uint32_t r3 = (raw >> 5) & 7, g3 = (raw >> 2) & 7, b2 = raw & 3;
            const uint32_t r5 = (r3 << 2) | (f.rep8 ? (r3 >> 1) : 0), g5 = (g3 << 2) | (f.rep8 ? (g3 >> 1) : 0);
            const uint32_t bh = b2 >> 1, bl = b2 & 1;
            const uint32_t b5 = (b2 << 3) | (f.rep8 ? ((bh << 2) | (bl << 1) | bh) : 0);
            return uint16_t((r5 << 10) | (g5 << 5) | b5);
        }
        return uint16_t(pal[f.bpp <= 4 ? raw & ((1u << f.bpp) - 1) : raw & 31] & 0x7FFF);
    };
    auto put = [&](int row, int col, uint32_t raw) {
        if (col < 0 || col >= e.w || row >= f.rows) return;
        const uint16_t c = colour(raw);
        if (c == 0 && !bgnd) return;
        out[size_t(row) * size_t(e.w) + size_t(col)] = argb(c);
    };
    if (f.packed) {
        size_t ra = 0;
        for (int row = 0; row < f.rows && ra + 4 <= avail; ++row) {
            const uint32_t hdr = be32(p + ra);
            const uint32_t off = f.bpp >= 8 ? ((hdr >> 16) & 0x3FF) : (hdr >> 24);
            const size_t nx = ra + size_t(off + 2) * 4;
            uint64_t bit = uint64_t(ra) * 8 + (f.bpp >= 8 ? 16 : 8);
            const uint64_t end = uint64_t(std::min(nx, avail)) * 8;
            int col = 0;
            while (bit + 2 <= end && col < 2048) {
                const uint32_t type = bits(p, avail, bit, 2); bit += 2;
                if (type == 0) break;
                const int count = int(bits(p, avail, bit, 6)) + 1; bit += 6;
                if (type == 1) for (int i = 0; i < count; ++i, bit += uint64_t(f.bpp)) put(row, col++ - f.skipx, bits(p, avail, bit, f.bpp));
                else if (type == 2) col += count;
                else { const uint32_t raw = bits(p, avail, bit, f.bpp); bit += uint64_t(f.bpp); for (int i = 0; i < count; ++i) put(row, col++ - f.skipx, raw); }
            }
            ra = nx;
        }
    } else if (f.lrform) {
        for (int row = 0; row < f.rows; ++row) {
            const size_t base = size_t(row >> 1) * f.stride;
            for (int i = f.skipx; i < f.width; ++i) {
                const size_t a = base + size_t(i) * 4 + ((row & 1) ? 2 : 0);
                if (a + 2 <= avail) put(row, i - f.skipx, (uint32_t(p[a]) << 8) | p[a + 1]);
            }
        }
    } else {
        for (int row = 0; row < f.rows; ++row) {
            const uint64_t bit0 = uint64_t(row) * f.stride * 8;
            for (int i = f.skipx; i < f.width; ++i) put(row, i - f.skipx, bits(p, avail, bit0 + uint64_t(i) * uint64_t(f.bpp), f.bpp));
        }
    }
}

} // namespace tdort::cel
