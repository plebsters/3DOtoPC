// hd_textures.cpp - HD texture packs (see hd_textures.h).
#include "hd_textures.h"
#include "png_write.h"
#include <cctype>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#include "stb_image.h"

namespace fs = std::filesystem;

namespace tdort {

std::string hd_key_name(uint64_t key) {
    char b[20];
    std::snprintf(b, sizeof b, "%016llx", static_cast<unsigned long long>(key));
    return b;
}

// <key>.plut: the colours as hex words, e.g. "0842 294A 2908 ...".
static std::vector<uint16_t> read_colours(const fs::path& p) {
    std::vector<uint16_t> v;
    std::ifstream f(p);
    std::string w;
    while (f >> w && v.size() < 32) v.push_back(uint16_t(std::strtoul(w.c_str(), nullptr, 16)));
    return v;
}

// <key>.rows: "w h" on the first line, then one row fingerprint (hex) a line.
static bool read_rows(const fs::path& p, std::vector<uint64_t>& keys, int& w, int& h) {
    std::ifstream f(p);
    if (!(f >> w >> h)) return false;
    std::string s;
    while (f >> s) keys.push_back(std::strtoull(s.c_str(), nullptr, 16));
    return !keys.empty();
}

static bool parse_key(const std::string& stem, uint64_t& key) {
    if (stem.size() != 16) return false;
    char* end = nullptr;
    key = std::strtoull(stem.c_str(), &end, 16);
    return end && *end == 0;
}

void HdTextures::set_folder(const std::string& game_dir) {
    const fs::path tex = fs::u8path(game_dir) / "textures";
    dir_ = tex.u8string() + std::string(1, char(fs::path::preferred_separator));
    std::error_code ec;
    if (std::getenv("TDORT_DUMP_TEXTURES")) fs::create_directories(tex / "dump", ec);
    dump_ = fs::is_directory(tex / "dump", ec);
    if (dump_)   // what an earlier run dumped is not dumped again
        for (auto& e : fs::directory_iterator(tex / "dump", ec)) {
            uint64_t k;
            if (e.path().extension() == ".png" && parse_key(e.path().stem().u8string(), k)) seen_.insert(k);
        }
    // Video frames: textures\video (upscaled) and textures\video\dump (collected); whole
    // screens in textures\video\screen and its dump. Frames are saved only when asked
    // for: textures\video\collect.txt exists (the pack tool's "Movies too" box).
    // AI-upscaled movies flickered and looked strange (every frame made up anew), so
    // collecting pictures no longer fills the drive with movie frames by default.
    // TDORT_OLD_VIDEO_DUMP=1: saved whenever pictures are collected, as before.
    video_dump_on_ = dump_ && (std::getenv("TDORT_OLD_VIDEO_DUMP") || fs::exists(tex / "video" / "collect.txt", ec));
    ec.clear();
    for (int v = 0; v < 2; ++v) {
        const fs::path vd = v ? tex / "video" / "screen" : tex / "video";
        for (auto& e : fs::directory_iterator(vd, ec)) {
            uint64_t k;
            if (e.path().extension() == ".png" && parse_key(e.path().stem().u8string(), k)) video_pack_[v].insert(k);
        }
        ec.clear();
        if (video_dump_on_)
            for (auto& e : fs::directory_iterator(vd / "dump", ec)) {
                uint64_t k;
                if (e.path().extension() == ".png" && parse_key(e.path().stem().u8string(), k)) video_seen_[v].insert(k);
            }
        ec.clear();
    }
    static const bool old_pack_rows = std::getenv("TDORT_OLD_PACK_ROWS") != nullptr;
    if (old_pack_rows) index_rows(tex.u8string(), true);
    if (dump_) index_rows((tex / "dump").u8string(), false);
    if (fs::is_directory(tex, ec))
        for (auto& e : fs::directory_iterator(tex, ec)) {
            uint64_t k;
            std::string ext = e.path().extension().u8string();
            for (char& c : ext) c = char(std::tolower(static_cast<unsigned char>(c)));
            if (ext == ".png" && parse_key(e.path().stem().u8string(), k)) pack_.insert(k);
        }
    // The pack's rows once its pictures are known: index_rows keeps only rows of pictures
    // the pack has, and it ran before they were listed, so it kept none and a picture drawn
    // in part was never replaced. Slayer's dungeon walls, drawn in strips when they are
    // close or run off the screen, showed blocky strips beside finished ones.
    // TDORT_OLD_PACK_ROWS=1: as before.
    if (!old_pack_rows) index_rows(tex.u8string(), true);
}

// Each level half the one above (odd sizes round up; the last row or column
// averages what it has), down to 1x1. A texel is the average of the opaque
// texels under it, weighted by their alpha, so transparent surroundings don't
// darken a sprite's edge; it's transparent (0xFFFF) where most of them are.
static void build_mips(HdTex& t, bool keep_argb) {
    const std::vector<uint32_t>* src = &t.argb;
    int w = t.w, h = t.h;
    while (w > 1 || h > 1) {
        HdTex::Level L;
        L.w = (w + 1) / 2; L.h = (h + 1) / 2;
        L.argb.resize(size_t(L.w) * L.h);
        L.c555.resize(L.argb.size());
        for (int y = 0; y < L.h; ++y)
            for (int x = 0; x < L.w; ++x) {
                uint32_t sa = 0, sr = 0, sg = 0, sb = 0, n = 0;
                for (int dy = 0; dy < 2; ++dy)
                    for (int dx = 0; dx < 2; ++dx) {
                        const int xx = x * 2 + dx, yy = y * 2 + dy;
                        if (xx >= w || yy >= h) continue;
                        const uint32_t c = (*src)[size_t(yy) * w + xx], a = c >> 24;
                        sa += a; sr += ((c >> 16) & 255) * a; sg += ((c >> 8) & 255) * a; sb += (c & 255) * a; ++n;
                    }
                const uint32_t a = n ? (sa + n / 2) / n : 0;
                uint32_t c = 0;
                if (sa) c = (a << 24) | (((sr + sa / 2) / sa) << 16) | (((sg + sa / 2) / sa) << 8) | ((sb + sa / 2) / sa);
                L.argb[size_t(y) * L.w + x] = c;
                L.c555[size_t(y) * L.w + x] = a < 128 ? uint16_t(0xFFFF)
                    : uint16_t((((c >> 19) & 31) << 10) | (((c >> 11) & 31) << 5) | ((c >> 3) & 31));
            }
        t.mips.push_back(std::move(L));
        src = &t.mips.back().argb;
        w = t.mips.back().w; h = t.mips.back().h;
    }
    if (!keep_argb) for (auto& L : t.mips) { L.argb.clear(); L.argb.shrink_to_fit(); }
}

// A replacement picture <stem>.png (and the colours it was made from, <stem>.plut).
// whole_screen: a video screen, shown as it is (its full colours kept, no mipmaps).
static std::unique_ptr<HdTex> load_tex(const std::string& stem, bool whole_screen = false) {
    std::unique_ptr<HdTex> t;
    std::ifstream f(fs::u8path(stem + ".png"), std::ios::binary);
    const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    int w = 0, h = 0, n = 0;
    if (unsigned char* px = bytes.empty() ? nullptr : stbi_load_from_memory(bytes.data(), int(bytes.size()), &w, &h, &n, 4)) {
        t = std::make_unique<HdTex>();
        t->w = w; t->h = h;
        t->argb.resize(size_t(w) * h);
        for (size_t i = 0; i < t->argb.size(); ++i)
            t->argb[i] = (uint32_t(px[i * 4 + 3]) << 24) | (uint32_t(px[i * 4]) << 16) | (uint32_t(px[i * 4 + 1]) << 8) | px[i * 4 + 2];
        for (uint32_t c : t->argb) if ((c >> 24) != 255) { t->opaque = false; break; }
        t->c555.resize(t->argb.size());
        for (size_t i = 0; i < t->argb.size(); ++i) {
            const uint32_t c = t->argb[i];
            t->c555[i] = (c >> 24) < 128 ? uint16_t(0xFFFF)
                                         : uint16_t((((c >> 19) & 31) << 10) | (((c >> 11) & 31) << 5) | ((c >> 3) & 31));
        }
        // Nearest-texel sampling (the default) needs only the 3DO pixels;
        // TDORT_HD_BILINEAR=1 blends the full-colour picture instead.
        static const bool bilinear = std::getenv("TDORT_HD_BILINEAR") != nullptr;
        static const bool old_mips = std::getenv("TDORT_OLD_HD_MIPMAPS") != nullptr;
        if (!old_mips && !whole_screen) build_mips(*t, bilinear);
        if (!bilinear && !whole_screen) { t->argb.clear(); t->argb.shrink_to_fit(); }
        stbi_image_free(px);
        t->ref = read_colours(fs::u8path(stem + ".plut"));
    }
    return t;
}

const HdTex* HdTextures::find(uint64_t key) {
    if (!enabled || !pack_.count(key)) return nullptr;
    auto it = loaded_.find(key);
    if (it != loaded_.end()) return it->second.get();
    std::unique_ptr<HdTex> t = load_tex(dir_ + hd_key_name(key));
    if (t) {
        auto pr = pack_rows_.find(key);
        if (pr != pack_rows_.end()) { t->src_w = pr->second.w; t->src_h = pr->second.h; }
    }
    const HdTex* r = t.get();
    loaded_[key] = std::move(t);          // a file that won't load stays null: not read again
    return r;
}

// With the queue full, a new picture is left for later: it is not marked seen,
// so the next time it is drawn it is tried again, and the game never waits for
// the PNG writers. A game whose pictures are mostly new (11,170 in one user's
// session with 60 fps on, 1% of them in the pack) had frames held up behind a
// queue of 512 and was unplayable with HD textures on.
// TDORT_OLD_DUMP_WAIT=1: one writer, the game waits, .plut/.rows written on it.
static bool old_dump_wait() { static const bool v = std::getenv("TDORT_OLD_DUMP_WAIT") != nullptr; return v; }

bool HdTextures::save_queue_full() {
    std::lock_guard<std::mutex> lk(save_m_);
    return save_q_.size() >= 256;
}

bool HdTextures::want_dump(uint64_t key) {
    if (!dump_ || seen_.count(key)) return false;
    if (!old_dump_wait() && save_queue_full()) return false;
    return seen_.insert(key).second;
}

void HdTextures::save_text(std::string path, std::string text) {
    if (old_dump_wait() || std::getenv("TDORT_OLD_DUMP_SYNC")) {
        std::ofstream f(fs::u8path(path)); f << text; return;
    }
    {
        std::lock_guard<std::mutex> lk(save_m_);
        if (!writer_.joinable()) {
            writer_ = std::thread([this] { writer_loop(); });
            const unsigned n = std::clamp(std::thread::hardware_concurrency() / 4, 1u, 3u);
            for (unsigned i = 0; i < n; ++i) more_writers_.emplace_back([this] { writer_loop(); });
        }
        SaveJob j; j.path = std::move(path); j.kind = 3; j.text = std::move(text);
        save_q_.push_back(std::move(j));
    }
    save_cv_.notify_one();
}

void HdTextures::dump(uint64_t key, const std::vector<uint32_t>& argb, int w, int h, const uint16_t* colours, int n) {
    if (w <= 0 || h <= 0) return;
    const std::string stem = dir_ + "dump" + std::string(1, char(fs::path::preferred_separator)) + hd_key_name(key);
    if (n > 0) {
        std::string t;
        for (int i = 0; i < n; ++i) { char b[8]; std::snprintf(b, sizeof b, "%04X", colours[i]); t += b; t += (i + 1 < n ? " " : "\n"); }
        save_text(stem + ".plut", std::move(t));
        dumped_colours_[key].assign(colours, colours + n);
    }
    save_png(stem + ".png", argb, w, h, 0);
}

// Collecting pictures compressed and wrote each new one in the middle of drawing
// the frame: Crash 'n Burn with the 60 fps switch had frames of 60-120 ms while a
// race's pictures were first seen (16,949 in one run), and the switch backed off.
// A thread of its own does it now; the game hands over a copy and goes on (and
// waits only when hundreds are still waiting). TDORT_OLD_DUMP_SYNC=1: as before.
void HdTextures::save_png(std::string path, const std::vector<uint32_t>& argb, int w, int h, int kind) {
    static const bool old_sync = std::getenv("TDORT_OLD_DUMP_SYNC") != nullptr;
    auto count = [this](int k) {
        if (k == 0) ++dumped_count_; else if (k == 1) ++video_dumped; else ++screen_dumped;
    };
    if (old_sync) {
        const std::vector<uint8_t> png = png_encode(argb.data(), w, h, true);
        std::ofstream f(fs::u8path(path), std::ios::binary);
        if (f.write(reinterpret_cast<const char*>(png.data()), std::streamsize(png.size()))) count(kind);
        return;
    }
    std::unique_lock<std::mutex> lk(save_m_);
    if (!writer_.joinable()) {
        writer_ = std::thread([this] { writer_loop(); });
        // More writers for the PNG encoding (a quarter of the cores, up to 4 in all).
        if (!old_dump_wait()) {
            const unsigned n = std::clamp(std::thread::hardware_concurrency() / 4, 1u, 3u);
            for (unsigned i = 0; i < n; ++i) more_writers_.emplace_back([this] { writer_loop(); });
        }
    }
    save_done_.wait(lk, [&] { return save_q_.size() < 512; });
    save_q_.push_back(SaveJob{std::move(path), argb, w, h, kind, {}});
    lk.unlock();
    save_cv_.notify_one();
}

void HdTextures::writer_loop() {
    std::unique_lock<std::mutex> lk(save_m_);
    for (;;) {
        save_cv_.wait(lk, [&] { return save_quit_ || !save_q_.empty(); });
        if (save_q_.empty()) return;                 // quitting, all saved
        SaveJob j = std::move(save_q_.front());
        save_q_.pop_front();
        ++save_busy_;
        lk.unlock();
        save_done_.notify_all();
        bool ok;
        if (j.kind == 3) {
            std::ofstream f(fs::u8path(j.path));
            ok = bool(f << j.text);
        } else {
            const std::vector<uint8_t> png = png_encode(j.argb.data(), j.w, j.h, true);
            std::ofstream f(fs::u8path(j.path), std::ios::binary);
            ok = bool(f.write(reinterpret_cast<const char*>(png.data()), std::streamsize(png.size())));
            f.close();
        }
        lk.lock();
        --save_busy_;
        if (ok) { if (j.kind == 0) ++dumped_count_; else if (j.kind == 1) ++video_dumped; else ++screen_dumped; }
        save_done_.notify_all();
    }
}

void HdTextures::flush() {
    std::unique_lock<std::mutex> lk(save_m_);
    save_done_.wait(lk, [&] { return save_q_.empty() && save_busy_ == 0; });
}

HdTextures::~HdTextures() {
    {
        std::lock_guard<std::mutex> lk(save_m_);
        save_quit_ = true;
    }
    save_cv_.notify_all();
    if (writer_.joinable()) writer_.join();          // what was handed over is still saved
    for (auto& t : more_writers_) if (t.joinable()) t.join();
}

// The colours a picture was dumped with, to tell whether it is drawn in other
// colours now. Only those dumped this session: a picture from an earlier one
// had its .plut read from disk the first time it was drawn, one file a picture,
// during play. With a dump folder of 100,000+ files (Doom: every wall strip is a
// picture) that was thousands of reads a second and an unplayable frame rate
// with HD textures. Such a picture drawn in new colours is not dumped again.
// TDORT_OLD_PLUT_READ=1: read them.
const std::vector<uint16_t>* HdTextures::dumped_colours(uint64_t key) {
    auto it = dumped_colours_.find(key);
    if (it == dumped_colours_.end()) {
        static const bool old_read = std::getenv("TDORT_OLD_PLUT_READ") != nullptr;
        if (!old_read) return nullptr;
        std::vector<uint16_t> v = read_colours(fs::u8path(dir_ + "dump" + std::string(1, char(fs::path::preferred_separator)) +
                                                          hd_key_name(key) + ".plut"));
        it = dumped_colours_.emplace(key, std::move(v)).first;
    }
    return it->second.empty() ? nullptr : &it->second;
}

bool HdTextures::want_video_dump(uint64_t key, bool screen) {
    return video_dump_on_ && !video_pack_[screen].count(key) && video_seen_[screen].insert(key).second;
}

static fs::path video_dir(const std::string& tex, bool screen) {
    return screen ? fs::u8path(tex) / "video" / "screen" : fs::u8path(tex) / "video";
}

void HdTextures::video_dump(uint64_t key, const std::vector<uint32_t>& argb, int w, int h, bool screen) {
    if (w <= 0 || h <= 0) return;
    const fs::path dir = video_dir(dir_, screen) / "dump";
    std::error_code ec;
    if (!video_dir_made_[screen]) { fs::create_directories(dir, ec); video_dir_made_[screen] = true; }
    save_png((dir / fs::u8path(hd_key_name(key) + ".png")).u8string(), argb, w, h, screen ? 2 : 1);
}

std::shared_ptr<const HdTex> HdTextures::find_video(uint64_t key, bool screen) {
    if (!enabled || !video_pack_[screen].count(key)) return nullptr;
    auto it = video_loaded_[screen].find(key);
    if (it != video_loaded_[screen].end()) return it->second;
    std::shared_ptr<const HdTex> t(load_tex((video_dir(dir_, screen) / fs::u8path(hd_key_name(key))).u8string(), screen).release());
    if (!t) { video_pack_[screen].erase(key); return nullptr; }   // won't load: not tried again
    // A film's frames are each drawn a few times and then never again (until it is
    // played again): keep the last 64. The drawing holds its own reference while its
    // rows are queued.
    auto& order = video_order_[screen];
    video_loaded_[screen][key] = t;
    order.push_back(key);
    if (order.size() > 64) { video_loaded_[screen].erase(order.front()); order.erase(order.begin()); }
    return t;
}

void HdTextures::index_rows(const std::string& folder, bool pack) {
    std::error_code ec;
    auto& pics = pack ? pack_rows_ : dump_rows_;
    auto& at = pack ? pack_row_at_ : dump_row_at_;
    for (auto& e : fs::directory_iterator(fs::u8path(folder), ec)) {
        uint64_t k;
        if (e.path().extension() != ".rows" || !parse_key(e.path().stem().u8string(), k)) continue;
        if (pack && !pack_.count(k)) continue;                // rows of a picture the pack has
        Rows r;
        if (!read_rows(e.path(), r.keys, r.w, r.h)) continue;
        for (size_t i = 0; i < r.keys.size(); ++i) at.emplace(r.keys[i], std::make_pair(k, int(i)));
        pics[k] = std::move(r);
    }
}

bool HdTextures::find_rows(const std::vector<uint64_t>& rows, bool pack, uint64_t& key, int& first_row) {
    if (rows.empty()) return false;
    auto& pics = pack ? pack_rows_ : dump_rows_;
    auto& at = pack ? pack_row_at_ : dump_row_at_;
    auto range = at.equal_range(rows[0]);
    for (auto it = range.first; it != range.second; ++it) {
        const Rows& r = pics[it->second.first];
        const int f = it->second.second;
        if (size_t(f) + rows.size() > r.keys.size()) continue;
        bool same = true;
        for (size_t i = 1; i < rows.size() && same; ++i) same = r.keys[size_t(f) + i] == rows[i];
        if (same) { key = it->second.first; first_row = f; return true; }
    }
    return false;
}

void HdTextures::dump_rows(uint64_t key, const std::vector<uint64_t>& rows, int w, int h) {
    if (rows.size() < 2) return;
    std::string t = std::to_string(w) + " " + std::to_string(h) + "\n";
    for (uint64_t r : rows) { t += hd_key_name(r); t += "\n"; }
    save_text(dir_ + "dump" + std::string(1, char(fs::path::preferred_separator)) + hd_key_name(key) + ".rows", std::move(t));
    Rows& d = dump_rows_[key];
    d.keys = rows; d.w = w; d.h = h;
    for (size_t i = 0; i < rows.size(); ++i) dump_row_at_.emplace(rows[i], std::make_pair(key, int(i)));
}

void HdTextures::note_missing(uint64_t key, int w, int h) {
    if (w * h < 256) return;
    Missing& m = missing_[key];
    m.w = w; m.h = h; ++m.count;
}

void HdTextures::write_missing() const {
    if (dir_.empty() || drawn_hd + drawn_plain == 0) return;   // nothing drawn at 2x-4x: nothing to say
    std::vector<std::pair<uint64_t, Missing>> v(missing_.begin(), missing_.end());
    std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.second.count > b.second.count; });
    if (v.size() > 2000) v.resize(2000);
    std::FILE* f = std::fopen((dir_ + "missing.txt").c_str(), "w");
    if (!f) return;
    std::fprintf(f, "# Pictures drawn without a replacement the last time the game ran with the pack on\n"
                    "# (16x16 and up, most drawn first): <name> <width> <height> <times drawn>\n");
    if (v.empty()) std::fprintf(f, "# none: every picture drawn had a replacement\n");
    for (auto& [k, m] : v) std::fprintf(f, "%016llx %d %d %llu\n", (unsigned long long)k, m.w, m.h, (unsigned long long)m.count);
    std::fclose(f);
}

} // namespace tdort
