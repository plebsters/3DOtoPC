// cel_extract.cpp - a converted game's pictures read straight from its disc
// files, for HD texture packs: no playing needed.
//
// Each picture goes to <game>\textures\dump\ under the same name the game gives
// it when it draws it (tdort/cel_image.h), with its colours (.plut) and rows
// (.rows), exactly as the runtime's dump mode writes them, so a pack made from
// these pictures is used by the game. Read:
//   - standard 3DO cel and animation files: CCB, PLUT and PDAT chunks (the
//     colour table and format of the last CCB/PLUT apply to the PDATs after
//     them), found anywhere in any file;
//   - Killing Time's stream file (ZStream): its objects are put back together
//     from the stream's pieces, then read as above, plus its "CARY" texture
//     sets (CCBs with offsets in place of pointers);
//   - Escape from Monster Manor's .loaf files (its walls and power-ups): a
//     table pairing each texture with a colour table, a count of textures,
//     then six words each (flags, preamble 0 and 1, width, height, data size),
//     the textures' packed pixels one after another, and the colour tables.
// A game that builds its pictures in code, decompresses them, or recolours
// them while playing still needs playing with collecting on (dump mode) for
// those.
#include "tdo/api.h"
#include "tdort/cel_image.h"
#include "cover.h"
#include <algorithm>
#include <array>
#include <cstdarg>
#include <cstring>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace tdort;

namespace {

struct Found { cel::Format f; size_t at = 0, len = 0; uint16_t plut[32] = {}; };

uint32_t be32(const std::vector<uint8_t>& b, size_t i) { return i + 4 <= b.size() ? cel::be32(&b[i]) : 0; }
uint16_t be16(const std::vector<uint8_t>& b, size_t i) { return i + 2 <= b.size() ? uint16_t((b[i] << 8) | b[i + 1]) : 0; }

// CCB / PLUT / PDAT chunks: a 4-letter id and a 32-bit size, anywhere in the file.
void chunk_pictures(const std::vector<uint8_t>& b, std::vector<Found>& out) {
    struct Tag { size_t at; int kind; size_t size; };
    std::vector<Tag> tags;
    const char* ids[3] = {"CCB ", "PLUT", "PDAT"};
    for (size_t i = 0; i + 8 <= b.size(); ++i) {
        for (int k = 0; k < 3; ++k)
            if (std::memcmp(&b[i], ids[k], 4) == 0) {
                const size_t size = be32(b, i + 4);
                if (size >= 8 && size <= b.size() - i) tags.push_back({i, k, size});
            }
    }
    bool have_ccb = false;
    uint32_t flags = 0, pre0 = 0, pre1 = 0;
    uint16_t plut[32] = {};
    for (const Tag& t : tags) {
        if (t.kind == 0 && t.size >= 80) {
            flags = be32(b, t.at + 12); pre0 = be32(b, t.at + 64); pre1 = be32(b, t.at + 68);
            have_ccb = true;
        } else if (t.kind == 1 && t.size >= 12) {
            const uint32_t n = be32(b, t.at + 8);
            if (n > 256) continue;
            std::memset(plut, 0, sizeof plut);
            for (uint32_t i = 0; i < n && i < 32 && t.at + 12 + i * 2 + 2 <= t.at + t.size; ++i) plut[i] = be16(b, t.at + 12 + i * 2);
        } else if (t.kind == 2 && have_ccb) {
            size_t at = t.at + 8, len = t.size - 8;
            uint32_t p0 = pre0, p1 = pre1;
            if (!(flags & 0x00400000u)) {          // the preamble starts the data
                if (len < 4) continue;
                p0 = be32(b, at); at += 4; len -= 4;
                if (!(flags & 0x200u)) { if (len < 4) continue; p1 = be32(b, at); at += 4; len -= 4; }
            }
            Found f;
            f.f = cel::format(flags, p0, p1);
            f.at = at; f.len = len;
            std::memcpy(f.plut, plut, sizeof plut);
            if (f.f.bpp) out.push_back(f);
        }
    }
}

// Escape from Monster Manor's .loaf files.
void loaf_pictures(const std::vector<uint8_t>& b, std::vector<Found>& out) {
    if (b.size() < 64 || std::memcmp(b.data(), "LOAF", 4) != 0) return;
    for (size_t at = 8; at + 4 < b.size() && at < 0x4000; at += 4) {
        const uint32_t cnt = be32(b, at);
        if (cnt < 1 || cnt > 256 || at + 4 + size_t(cnt) * 24 > b.size()) continue;
        bool ok = true;
        uint64_t total = 0;
        for (uint32_t i = 0; i < cnt && ok; ++i) {
            const size_t r = at + 4 + size_t(i) * 24;
            const uint32_t fl = be32(b, r), p0 = be32(b, r + 4), w = be32(b, r + 12), h = be32(b, r + 16), sz = be32(b, r + 20);
            ok = (fl & 0x200u) && cel::format(fl, p0, 0).bpp && w > 0 && w <= 1024 && h > 0 && h <= 1024 && sz > 0 && sz < b.size();
            total += sz;
        }
        size_t data = at + 4 + size_t(cnt) * 24;
        if (!ok || data + total > b.size()) continue;
        // which colour table each texture uses: (texture, table, PIXC) triples before the records
        std::map<uint32_t, uint32_t> table_of;
        for (size_t t = 12; t + 12 <= at; t += 12)
            if (be32(b, t + 8)) table_of.emplace(be32(b, t), be32(b, t + 4));
        // the colour tables after the pixels: a count, a size, then 32 entries each
        std::vector<std::array<uint16_t, 32>> tables;
        const size_t pl = data + size_t(total);
        const uint32_t n = be32(b, pl), size = be32(b, pl + 4);
        if (n > 0 && n < 1024 && size == n * 64 && pl + 8 + size <= b.size())
            for (uint32_t i = 0; i < n; ++i) {
                std::array<uint16_t, 32> t{};
                for (int k = 0; k < 32; ++k) t[k] = be16(b, pl + 8 + i * 64 + size_t(k) * 2);
                tables.push_back(t);
            }
        for (uint32_t i = 0; i < cnt; ++i) {
            const size_t r = at + 4 + size_t(i) * 24;
            Found f;
            f.f = cel::format(be32(b, r), be32(b, r + 4), be32(b, r + 8));
            f.at = data; f.len = be32(b, r + 20);
            auto it = table_of.find(i);
            const uint32_t ti = it != table_of.end() ? it->second : 0;
            if (ti < tables.size()) std::memcpy(f.plut, tables[ti].data(), sizeof f.plut);
            out.push_back(f);
            data += f.len;
        }
        return;
    }
}

// Killing Time's world textures: "CARY" objects inside its stream file. A count
// and a size, then the offset of each CCB (68 bytes, the game's own layout with
// offsets from the object's start in place of the source and colour table
// pointers), the packed pixels and the 32-entry colour tables.
void cary_pictures(const std::vector<uint8_t>& b, std::vector<Found>& out) {
    if (b.size() < 32 || std::memcmp(b.data(), "CARY", 4) != 0) return;
    std::vector<uint32_t> at;
    for (size_t i = 16; i + 4 <= b.size() && at.size() < 4096; i += 4) {
        const uint32_t o = be32(b, i);
        if (o == 0 || o + 68 > b.size() || (!at.empty() && o <= at.back())) break;
        if (!at.empty() && i >= at.front()) break;
        at.push_back(o);
    }
    for (const uint32_t r : at) {
        const uint32_t flags = be32(b, r), src = be32(b, r + 8), plut = be32(b, r + 12);
        if (!(flags & 0x00400000u) || src >= b.size()) continue;           // the preamble is in the CCB
        Found f;
        f.f = cel::format(flags, be32(b, r + 52), be32(b, r + 56));
        if (!f.f.bpp) continue;
        f.at = src; f.len = b.size() - src;
        if (plut && plut + 64 <= b.size())
            for (int k = 0; k < 32; ++k) f.plut[k] = be16(b, plut + size_t(k) * 2);
        out.push_back(f);
    }
}

// A DataStreamer file (Killing Time's ZStream, hundreds of MB): chunks of a
// 4-letter id and a size; the game's objects are cut into "JOIN" chunks, a
// header (JHDR: total size, then the first piece) and pieces (JDAT) on the
// same channel. Each whole object is handed to `each` and dropped.
template <class F>
bool stream_objects(const fs::path& path, uint64_t file_size, F&& each) {
    std::ifstream f(path, std::ios::binary);
    uint8_t h[40];
    if (!f.read(reinterpret_cast<char*>(h), 8)) return false;
    auto letters = [](const uint8_t* p) { for (int i = 0; i < 4; ++i) if (p[i] < 'A' || p[i] > 'Z') return false; return true; };
    if (!letters(h) || cel::be32(h + 4) < 8 || cel::be32(h + 4) > file_size) return false;
    std::map<std::pair<uint32_t, uint32_t>, std::pair<uint32_t, std::vector<uint8_t>>> open;
    uint64_t pos = 0;
    size_t objects = 0;
    std::vector<uint8_t> body;
    while (pos + 24 <= file_size) {
        f.seekg(std::streamoff(pos));
        if (!f.read(reinterpret_cast<char*>(h), 24)) break;
        const uint32_t size = cel::be32(h + 4);
        if (!letters(h) || size < 8 || pos + size > file_size) break;
        if (std::memcmp(h, "JOIN", 4) == 0 && size > 28) {
            const uint32_t ch = cel::be32(h + 12), sub = cel::be32(h + 16);
            body.resize(size - 24);
            if (!f.read(reinterpret_cast<char*>(body.data()), std::streamsize(body.size()))) break;
            const auto key = std::make_pair(sub, ch);
            size_t from = 0, n = 0;
            uint32_t total = 0;
            if (std::memcmp(h + 20, "JHDR", 4) == 0 && body.size() >= 16) {
                total = cel::be32(&body[0]); n = cel::be32(&body[12]); from = 16;
                if (total > (64u << 20)) { open.erase(key); total = 0; }
                else open[key] = {total, {}};
            } else if (std::memcmp(h + 20, "JDAT", 4) == 0 && body.size() >= 4) {
                n = cel::be32(&body[0]); from = 4;
            }
            auto it = open.find(key);
            if (it != open.end() && from) {
                n = std::min(n, body.size() - from);
                auto& [want, data] = it->second;
                data.insert(data.end(), body.begin() + std::ptrdiff_t(from), body.begin() + std::ptrdiff_t(from + n));
                if (data.size() >= want) { data.resize(want); each(data); ++objects; open.erase(it); }
            }
        }
        pos += (uint64_t(size) + 3) & ~uint64_t(3);
    }
    return objects > 0;
}

// ---- Crash 'n Burn's movies (Crystal Dynamics' own codec) ------------------------
// /BIGFILE: u32 member count, then from +52 (u32 length, u32 offset) per member held
// here, then the names of the continuation files (EXTRA.0..); EXTRA.n are movies too.
// A movie is a stream of big-endian words, as the game's own FMV_DecompressFrame reads
// it (launchme 0x39D0, frames drawn by 0x48AC / 0x4A94):
//   0  bw bh n bpp        the block dictionary: n blocks of bw x bh, bpp bytes a pixel
//   1  w h <codes>        a frame of w x h blocks, every block coded
//   9  w h <mask> <codes> a frame, only the blocks whose mask bit is set (msb first)
//   7  t                  timing;  4 n <n bytes>: other data (sound);  2, 3: the end
//   FFFF:id <8 words>     a block defined outside a frame;  anything else: passed over
// Codes are 16-bit, two to a word (high half first): FFFF (high half only) = the
// word's low half is a block id, defined by the 8 words after it and drawn here;
// FFFD = filler (no block: lines a definition up on a word); else a block id to draw.
// A definition's pixels come in a serpentine order and are stored as the frame buffer
// keeps them: LRFORM, a word per column holding a line pair. Checked against the
// game: its intro's 163 screens and a racer's 180 frames, byte for byte.
template <class F>
bool cnb_movie(const uint8_t* p, size_t n, F&& each) {
    const size_t nw = n / 4;
    auto w32 = [&](size_t i) { return cel::be32(p + i * 4); };
    std::map<uint32_t, std::array<uint32_t, 8>> dict;
    auto define = [&](uint32_t id, size_t i) {
        std::array<uint32_t, 8> o{};
        for (int g = 0; g < 2; ++g) {
            const uint32_t r0 = w32(i + g * 4), r1 = w32(i + g * 4 + 1), r2 = w32(i + g * 4 + 2), r3 = w32(i + g * 4 + 3);
            o[g * 4] = (r1 << 16) | (r2 >> 16);
            o[g * 4 + 1] = (r1 & 0xFFFF0000u) | (r2 & 0xFFFFu);
            o[g * 4 + 2] = (r3 >> 16) | (r0 << 16);
            o[g * 4 + 3] = (r3 & 0xFFFFu) | (r0 & 0xFFFF0000u);
        }
        dict[id] = o;
    };
    std::vector<uint32_t> buf;
    bool has_dict = false;
    size_t frames = 0, i = 0;
    while (i < nw) {
        const uint32_t c = w32(i++);
        if (c == 0) {
            if (i + 4 > nw) return false;
            if (w32(i) != 4 || w32(i + 1) != 4 || w32(i + 3) != 2 || w32(i + 2) > 65536) return false;
            has_dict = true; i += 4;
        } else if (c == 1 || c == 9) {
            if (!has_dict || i + 2 > nw) return false;
            const uint32_t W = w32(i), H = w32(i + 1);
            i += 2;
            if (W == 0 || H == 0 || W > 128 || H > 128) return false;
            const size_t bufw = W * 4;
            if (buf.size() != bufw * H * 2) buf.assign(bufw * H * 2, 0u);
            size_t mask = 0;
            if (c == 9) { mask = i; i += (W * H + 31) / 32; if (i > nw) return false; }
            int half = 0; uint32_t cur = 0;
            for (uint32_t cell = 0; cell < W * H; ++cell) {
                if (c == 9 && !((w32(mask + cell / 32) >> (31 - cell % 32)) & 1)) continue;
                uint32_t code;
                for (;;) {
                    if (half == 0) { if (i >= nw) return false; cur = w32(i++); code = cur >> 16; }
                    else code = cur & 0xFFFFu;
                    if (code == 0xFFFF) {
                        if (i + 8 > nw) return false;
                        code = cur & 0xFFFFu; define(code, i); i += 8;
                        break;
                    }
                    half ^= 1;
                    if (code != 0xFFFD) break;
                }
                auto d = dict.find(code);
                if (d == dict.end()) continue;
                const size_t base = size_t(cell / W) * 2 * bufw + size_t(cell % W) * 4;
                std::copy(d->second.begin(), d->second.begin() + 4, buf.begin() + std::ptrdiff_t(base));
                std::copy(d->second.begin() + 4, d->second.end(), buf.begin() + std::ptrdiff_t(base + bufw));
            }
            ++frames;
            each(int(W), int(H), buf);
            if (i + 1 < nw && w32(i) == 7) i += 2;
        } else if (c == 2 || c == 3) {
            break;
        } else if (c == 4) {
            if (i >= nw) return false;
            const uint32_t len = w32(i++);
            if (len % 4) return false;
            i += len / 4;
        } else if (c == 7) {
            ++i;
        } else if ((c >> 16) == 0xFFFF) {
            if (i + 8 > nw) return false;
            define(c & 0xFFFFu, i); i += 8;
        }   // anything else: passed over, as the game does
    }
    return frames > 0;
}

// BIGFILE's members (offset, length), or none if it isn't one.
std::vector<std::pair<uint64_t, uint32_t>> cnb_bigfile(const fs::path& path, uint64_t size) {
    std::vector<std::pair<uint64_t, uint32_t>> m;
    std::ifstream f(path, std::ios::binary);
    std::vector<uint8_t> h(2048);
    if (size < 4096 || !f.read(reinterpret_cast<char*>(h.data()), 2048)) return m;
    const uint32_t total = cel::be32(&h[0]);
    if (total == 0 || total > 512) return m;
    uint64_t last = 0;
    for (size_t o = 52; o + 8 <= 2048 && m.size() < total; o += 8) {
        bool name = h[o] != 0;
        for (size_t k = 0; k < 8 && name; ++k) name = h[o + k] == 0 || (h[o + k] >= 32 && h[o + k] < 127);
        if (name) break;
        const uint32_t len = cel::be32(&h[o]), off = cel::be32(&h[o + 4]);
        if (off < last || off % 2048 || uint64_t(off) + len > size) break;
        if (off == 0) break;
        m.emplace_back(off, len);
        last = off;
    }
    if (m.empty() || m.front().first != 2048) m.clear();
    return m;
}

std::string hex16(uint64_t k) { char b[20]; std::snprintf(b, sizeof b, "%016llx", static_cast<unsigned long long>(k)); return b; }

}  // namespace

extern "C" TDO_API int32_t tdo_collect_textures(const char* game_dir, tdo_log_cb log, void* user) {
    auto say = [&](int level, const char* f, ...) {
        if (!log) return;
        char b[1024]; va_list ap; va_start(ap, f); std::vsnprintf(b, sizeof b, f, ap); va_end(ap);
        log(level, b, user);
    };
    if (!game_dir) return -1;
    try {
        const fs::path game = fs::u8path(game_dir);
        const fs::path dump = game / "textures" / "dump";
        std::error_code ec;
        std::vector<fs::path> roots;
        for (auto& e : fs::directory_iterator(game, ec)) {
            const std::string n = e.path().filename().u8string();
            if (e.is_directory(ec) && (n == "data" || n.rfind("data_disc", 0) == 0)) roots.push_back(e.path());
        }
        if (roots.empty()) { say(2, "no data folder in %s: is it a converted game?", game.u8string().c_str()); return -1; }
        fs::create_directories(dump, ec);
        size_t files = 0, found = 0, added = 0, already = 0;
        std::set<uint64_t> seen;
        // every picture in one file's (or one stream object's) bytes
        auto take = [&](const std::vector<uint8_t>& b) {
            std::vector<Found> pics;
            chunk_pictures(b, pics);
            loaf_pictures(b, pics);
            cary_pictures(b, pics);
            for (const Found& p : pics) {
                if (p.at >= b.size()) continue;
                const uint8_t* d = &b[p.at];
                const size_t avail = std::min(p.len, b.size() - p.at);
                const cel::Extent e = cel::extent(p.f, d, avail);
                if (!e.ok || e.w * p.f.rows < 4) continue;          // a dot is no picture worth upscaling
                const uint64_t key = cel::base_key(p.f, d, e);
                if (!seen.insert(key).second) continue;
                ++found;
                const std::string stem = (dump / hex16(key)).u8string();
                if (fs::exists(fs::u8path(stem + ".png"), ec)) { ++already; continue; }
                std::vector<uint32_t> argb;
                cel::decode(p.f, d, avail, e, p.plut, argb);
                tdo::Image img;
                img.w = e.w; img.h = p.f.rows;
                img.rgba.resize(argb.size() * 4);
                bool any = false;
                for (size_t i = 0; i < argb.size(); ++i) {
                    const uint32_t c = argb[i];
                    img.rgba[i * 4] = uint8_t(c >> 16); img.rgba[i * 4 + 1] = uint8_t(c >> 8);
                    img.rgba[i * 4 + 2] = uint8_t(c); img.rgba[i * 4 + 3] = uint8_t(c >> 24);
                    any = any || (c >> 24);
                }
                if (!any) continue;                                  // all transparent
                uint16_t cols[32];
                const int nc = cel::palette(p.f, p.plut, cols);
                if (nc) {
                    std::ofstream pf(fs::u8path(stem + ".plut"));
                    for (int i = 0; i < nc; ++i) { char h[8]; std::snprintf(h, sizeof h, "%04X", cols[i]); pf << h << (i + 1 < nc ? " " : "\n"); }
                }
                if (!p.f.lrform && p.f.rows >= 2) {
                    const std::vector<uint64_t> rows = cel::row_keys(p.f, d, e);
                    if (rows.size() >= 2) {
                        std::ofstream rf(fs::u8path(stem + ".rows"));
                        rf << e.w << " " << p.f.rows << "\n";
                        for (uint64_t r : rows) rf << hex16(r) << "\n";
                    }
                }
                if (tdo::save_cover(img, fs::u8path(stem + ".png"))) ++added;
            }
        };
        // Movie frames (Crash 'n Burn): a 128x96 frame is drawn as a cel (FMV's CCB
        // buffer: its CCB's own words), so its picture name is the cel's and it goes to
        // textures\video\dump; a 256x144 one (the intro) is written onto a black
        // screen at (35, 48), so it goes to textures\video\screen\dump as that screen,
        // named as the game names a screen (hd_textures.h).
        const fs::path vdump = game / "textures" / "video" / "dump", sdump = game / "textures" / "video" / "screen" / "dump";
        // Only when movie frames are asked for (textures\video\collect.txt: the pack tool's
        // "Movies too" box): AI-upscaled movies flickered, so they aren't made by default.
        const bool want_movies = fs::exists(game / "textures" / "video" / "collect.txt", ec);
        ec.clear();
        size_t vframes = 0, vnew = 0;
        std::set<uint64_t> vseen;
        auto movie_frame = [&](int W, int H, const std::vector<uint32_t>& buf) {
            if (W == 32 && H == 24) {
                std::vector<uint8_t> bytes(buf.size() * 4);
                for (size_t k = 0; k < buf.size(); ++k) {
                    bytes[k * 4] = uint8_t(buf[k] >> 24); bytes[k * 4 + 1] = uint8_t(buf[k] >> 16);
                    bytes[k * 4 + 2] = uint8_t(buf[k] >> 8); bytes[k * 4 + 3] = uint8_t(buf[k]);
                }
                const cel::Format f = cel::format(0x5F66C120u, 0x40000BD6u, 0x007E187Fu);
                const cel::Extent e = cel::extent(f, bytes.data(), bytes.size());
                if (!e.ok) return;
                const uint64_t key = cel::base_key(f, bytes.data(), e);
                if (!vseen.insert(key).second) return;
                ++vframes;
                const fs::path out = vdump / fs::u8path(hex16(key) + ".png");
                if (fs::exists(out, ec)) return;
                uint16_t plut[32] = {};
                std::vector<uint32_t> argb;
                cel::decode(f, bytes.data(), bytes.size(), e, plut, argb);
                tdo::Image img;
                img.w = e.w; img.h = f.rows;
                img.rgba.resize(argb.size() * 4);
                for (size_t k = 0; k < argb.size(); ++k) {
                    const uint32_t c = argb[k];
                    img.rgba[k * 4] = uint8_t(c >> 16); img.rgba[k * 4 + 1] = uint8_t(c >> 8);
                    img.rgba[k * 4 + 2] = uint8_t(c); img.rgba[k * 4 + 3] = uint8_t(c >> 24);
                }
                if (vnew == 0) fs::create_directories(vdump, ec);
                if (tdo::save_cover(img, out)) ++vnew;
            } else if (W == 64 && H == 36) {
                constexpr int SW = 320, SH = 240, X0 = 35, Y0 = 48;
                std::vector<uint32_t> scr(size_t(SW) * SH, 0u);
                const int fw = W * 4, fh = H * 4;
                for (int y = 0; y < fh && Y0 + y < SH; ++y)
                    for (int x = 0; x < fw && X0 + x < SW; ++x) {
                        const uint32_t word = buf[size_t(y / 2) * size_t(fw) + size_t(x)];
                        const uint32_t px = (y & 1 ? word : word >> 16) & 0x7FFFu;
                        const uint32_t r = (px >> 10) & 31, g = (px >> 5) & 31, b = px & 31;
                        scr[size_t(Y0 + y) * SW + size_t(X0 + x)] =
                            px ? ((r << 19 | (r >> 2) << 16) | (g << 11 | (g >> 2) << 8) | (b << 3 | b >> 2)) : 0u;
                    }
                uint64_t key = 1469598103934665603ull ^ uint64_t(SH);
                for (uint32_t v : scr) key = (key ^ (v & 0xFFFFFFu)) * 1099511628211ull;
                if (!vseen.insert(key).second) return;
                ++vframes;
                const fs::path out = sdump / fs::u8path(hex16(key) + ".png");
                if (fs::exists(out, ec)) return;
                tdo::Image img;
                img.w = SW; img.h = SH;
                img.rgba.resize(scr.size() * 4);
                for (size_t k = 0; k < scr.size(); ++k) {
                    img.rgba[k * 4] = uint8_t(scr[k] >> 16); img.rgba[k * 4 + 1] = uint8_t(scr[k] >> 8);
                    img.rgba[k * 4 + 2] = uint8_t(scr[k]); img.rgba[k * 4 + 3] = 255;
                }
                if (vnew == 0 || !fs::exists(sdump, ec)) fs::create_directories(sdump, ec);
                if (tdo::save_cover(img, out)) ++vnew;
            }
        };
        for (const fs::path& root : roots)
            for (auto it = fs::recursive_directory_iterator(root, ec); it != fs::recursive_directory_iterator(); it.increment(ec)) {
                if (ec) break;
                // the disc's System folder is the OS's own (fonts, drivers)
                if (it.depth() == 0 && it->is_directory(ec) && it->path().filename() == "System") { it.disable_recursion_pending(); continue; }
                if (!it->is_regular_file(ec)) continue;
                const uint64_t size = it->file_size(ec);
                ++files;
                if (stream_objects(it->path(), size, take)) continue;
                // Crash 'n Burn's movie archive, each member read on its own
                if (const auto members = want_movies ? cnb_bigfile(it->path(), size) : std::vector<std::pair<uint64_t, uint32_t>>{};
                    !members.empty()) {
                    std::ifstream f(it->path(), std::ios::binary);
                    std::vector<uint8_t> m;
                    for (const auto& [off, len] : members) {
                        if (len < 24) continue;
                        m.resize(len);
                        f.seekg(std::streamoff(off));
                        if (!f.read(reinterpret_cast<char*>(m.data()), std::streamsize(len))) break;
                        cnb_movie(m.data(), m.size(), movie_frame);
                    }
                    continue;
                }
                if (size > (64u << 20)) continue;
                std::ifstream f(it->path(), std::ios::binary);
                const std::vector<uint8_t> b((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
                // a whole file that is one such movie (EXTRA.0..): its first word is a command
                if (want_movies && b.size() >= 24 && (cel::be32(b.data()) == 0 || cel::be32(b.data()) == 4) && cnb_movie(b.data(), b.size(), movie_frame))
                    continue;
                take(b);
            }
        if (vframes)
            say(0, "Movie frames: %zu, %zu new (in textures\\video)", vframes, vnew);
        say(0, "Read %zu files: %zu pictures, %zu new (in %s)%s", files, found, added, dump.u8string().c_str(),
            already ? (", " + std::to_string(already) + " were there already").c_str() : "");
        return int32_t(added);
    } catch (const std::exception& ex) { say(2, "collecting pictures failed: %s", ex.what()); return -1; }
}
