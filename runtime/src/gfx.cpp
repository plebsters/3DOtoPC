// gfx.cpp - framebuffer scan-out and a software implementation of the 3DO
// CEL engine (data unpacker, pixel decoder, pixel processor, projector).
#include "tdort/gfx.h"
#include "hd_textures.h"
#include "tdort/cel_image.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <functional>
#include <thread>

namespace tdort {

namespace {
// Runs f(0) .. f(n-1) at once: f(0) on the calling thread, the rest on helper
// threads kept for the whole run. The finer picture's colour conversion, its
// shrinking and the smoothing of movies each started and joined up to four
// threads every frame; with the 60 fps switch that is three times as often,
// and starting a thread costs a good deal more on Windows than here.
// TDORT_OLD_FRAME_THREADS=1: new threads every time, as before.
class FrameBands {
public:
    static void run(int n, const std::function<void(int)>& f) {
        if (n <= 0) return;
        if (n == 1) { f(0); return; }
        static const bool old = std::getenv("TDORT_OLD_FRAME_THREADS") != nullptr;
        if (old) {
            std::vector<std::thread> th;
            for (int i = 1; i < n; ++i) th.emplace_back(f, i);
            f(0);
            for (auto& t : th) t.join();
            return;
        }
        get().go(n, f);
    }
    ~FrameBands() {
        { std::lock_guard<std::mutex> lk(m_); quit_ = true; }
        cv_.notify_all();
        for (auto& t : th_) t.join();
    }
private:
    static FrameBands& get() { static FrameBands b; return b; }
    void go(int n, const std::function<void(int)>& f) {
        std::lock_guard<std::mutex> one(busy_);          // one batch at a time
        std::unique_lock<std::mutex> lk(m_);
        while (int(th_.size()) < n - 1) th_.emplace_back([this] { loop(); });
        job_ = &f; next_ = 1; n_ = n; pending_ = n - 1;
        lk.unlock();
        cv_.notify_all();
        f(0);
        lk.lock();
        done_.wait(lk, [&] { return pending_ == 0; });
        job_ = nullptr; n_ = 0;
    }
    void loop() {
        std::unique_lock<std::mutex> lk(m_);
        for (;;) {
            cv_.wait(lk, [&] { return quit_ || next_ < n_; });
            if (quit_) return;
            const int i = next_++;
            const std::function<void(int)>* f = job_;
            lk.unlock();
            (*f)(i);
            lk.lock();
            if (--pending_ == 0) done_.notify_one();
        }
    }
    std::mutex m_, busy_;
    std::condition_variable cv_, done_;
    std::vector<std::thread> th_;
    const std::function<void(int)>* job_ = nullptr;
    int next_ = 0, n_ = 0, pending_ = 0;
    bool quit_ = false;
};
}  // namespace

// CCB flag bits
enum : uint32_t {
    kSkip = 0x80000000, kLast = 0x40000000, kNpAbs = 0x20000000, kSpAbs = 0x10000000, kPpAbs = 0x08000000,
    kLdSize = 0x04000000, kLdPrs = 0x02000000, kLdPpmp = 0x01000000, kLdPlut = 0x00800000, kCcbPre = 0x00400000,
    kYoxy = 0x00200000,
    kAcw = 0x00040000, kAccw = 0x00020000, kPxor = 0x00000800, kPacked = 0x00000200, kPlutPos = 0x00000040,
    kBgnd = 0x00000020, kNoBlk = 0x00000010, kMaria = 0x00001000,
};
// Preamble bits
enum : uint32_t { kPre0Bgnd = 0x40000000, kPre0Uncoded = 0x00000010, kPre0Rep8 = 0x00000008, kPre1LrForm = 0x00000800 };

static inline uint32_t rd32(const Memory& m, uint32_t a) { return a < kRamEnd - 3 ? load_be32(&m.ram[a]) : 0; }
static inline uint16_t rd16(const Memory& m, uint32_t a) {
    return a < kRamEnd - 1 ? uint16_t((m.ram[a] << 8) | m.ram[a + 1]) : 0;
}

// Big-endian bit reader over guest memory.
static inline uint32_t bits_at(const Memory& m, uint64_t bitpos, int n) {
    // Up to 24 bits from a 4-byte big-endian window (cel pixels are at most
    // 16 bits); bit by bit only at the very end of memory.
    const uint64_t first = bitpos >> 3;
    if (n > 0 && n <= 24 && first + 4 <= kRamEnd) {
        const uint8_t* q = &m.ram[size_t(first)];
        const uint32_t w = (uint32_t(q[0]) << 24) | (uint32_t(q[1]) << 16) | (uint32_t(q[2]) << 8) | q[3];
        return (w << (bitpos & 7)) >> (32 - n);
    }
    uint32_t v = 0;
    for (int i = 0; i < n; ++i, ++bitpos) {
        uint32_t byte = uint32_t(bitpos >> 3);
        uint32_t b = byte < kRamEnd ? m.ram[byte] : 0;
        v = (v << 1) | ((b >> (7 - (bitpos & 7))) & 1);
    }
    return v;
}

static inline uint32_t rgb555_to_xrgb(uint32_t p) {
    uint32_t r = (p >> 10) & 31, g = (p >> 5) & 31, b = p & 31;
    return (r << 19 | (r >> 2) << 16) | (g << 11 | (g >> 2) << 8) | (b << 3 | b >> 2);
}

// One 16-bit frame buffer pixel of screen line y to XRGB, through the VDL
// colour table when there is one.
//
// The table has one row per line of the TV picture, so a buffer shown lower
// down (a display list whose first lines are blank) looks up its colours at
// buffer line + top. Real Doom's list leaves 20 blank lines and loads its
// darker colours from line 20: read by buffer line, the top 20 lines of the
// view used the blank lines' standard colours and showed a light band, and the
// status bar's top labels took the view's colours and came out too dark.
// TDORT_OLD_VDL_CLUT_LINES=1: looked up by buffer line, as before.
static inline int clut_line(int y, int top) {
    static const bool old = std::getenv("TDORT_OLD_VDL_CLUT_LINES") != nullptr;
    return std::clamp(old ? y : y + top, 0, int(Gfx::kHeight) - 1);
}
static inline uint32_t display_pixel(uint32_t pix, int y, const std::vector<uint32_t>& clut, uint32_t bg) {
    if (pix == 0) {                                              // a 0 pixel shows the background colour, not entry 0
        const size_t row = size_t(Gfx::kHeight) * 32 + size_t(y);    // the display list's own for this line (parse_vdl_clut)
        return row < clut.size() && (clut[row] >> 31) ? clut[row] & 0xFFFFFFu : bg;
    }
    if (clut.size() >= size_t(Gfx::kHeight) * 32) {
        const uint32_t* t = &clut[size_t(y) * 32];
        // bit 15: the colour table is bypassed, unless the line's display
        // control turned that off (bit 31 of its entry 0; see parse_vdl_clut)
        if ((pix & 0x8000) && !(t[0] & 0x80000000u)) return rgb555_to_xrgb(pix & 0x7FFF);
        return (t[(pix >> 10) & 31] & 0xFF0000) | (t[(pix >> 5) & 31] & 0xFF00) | (t[pix & 31] & 0xFF);
    }
    return rgb555_to_xrgb(pix & 0x7FFF);
}

const uint32_t* Gfx::scan_out() {
    ++frame_no_;
    // A screen of another size (a PAL disc's 384x288, a wider bitmap): read
    // with its own line width and shrunk to the window's picture. Powers
    // Kingdom's European disc draws on 384-wide screens; read 320 pixels a
    // line pair, its picture came out as torn horizontal stripes.
    if (display_width_ != kWidth || display_lines_ > kHeight || display_field_ > kHeight) return scan_out_resized();
    const int lines = std::clamp(display_lines_, 1, int(kHeight));
    const uint32_t bytes = kWidth * uint32_t(lines) * 2;
    // No valid display buffer yet: the last picture stays (and is enlarged
    // below, so out_frame() is always a full-size picture).
    if (display_addr_ == 0 || display_addr_ >= kRamEnd || display_addr_ > kRamEnd - bytes) { scale_up(-1, lines); return frame_.data(); }
    const uint8_t* src = &mem_.ram[display_addr_];
    std::fill(frame_.begin() + lines * kWidth, frame_.end(), 0u);
    const int top_line = display_top_ < 0 ? -1 : std::clamp(display_top_, 0, int(kHeight) - lines);
    for (int y = 0; y < lines; ++y) {
        const int cy = clut_line(y, top_line);
        for (int x = 0; x < kWidth; ++x) {
            uint32_t pix;
            if (lrform) {
                const uint8_t* w = src + ((y >> 1) * kWidth + x) * 4;
                uint32_t word = load_be32(w);
                pix = (y & 1) ? (word & 0xFFFF) : (word >> 16);
            } else {
                const uint8_t* p = src + (y * kWidth + x) * 2;
                pix = (uint32_t(p[0]) << 8) | p[1];
            }
            frame_[y * kWidth + x] = display_pixel(pix, cy, clut_, bg_);
        }
    }
    // At 1x the whole picture is blended as the console's display does it when the game
    // turned averaging on (Road Rash: its dithered movies and everything else). At 2x-4x
    // only the pictures the game writes itself are (see smooth_area). Off with the pause
    // menu's Smoothing or TDORT_OLD_DISPLAY_AVG=1.
    if (scale_ <= 1 && avg_ && smooth_on) {
        avg_tmp_.resize(size_t(kWidth) * size_t(lines));
        blend_avg(frame_.data(), kWidth, lines, avg_, avg_tmp_.data());
        std::copy(avg_tmp_.begin(), avg_tmp_.end(), frame_.begin());
    }
    scale_up(lrform ? shadow_for(display_addr_, kWidth, lines, false) : -1, lines);
    // A short screen sits lower, with the black lines split above and below.
    if (const int top = std::clamp(display_top_, 0, int(kHeight) - lines); top > 0) {
        std::copy_backward(frame_.begin(), frame_.begin() + size_t(lines) * kWidth, frame_.begin() + size_t(lines + top) * kWidth);
        std::fill(frame_.begin(), frame_.begin() + size_t(top) * kWidth, 0u);
        if (scale_ > 1 && !hi_frame_.empty()) {
            const size_t W = size_t(kWidth) * scale_, n = size_t(lines) * scale_ * W, off = size_t(top) * scale_ * W;
            std::copy_backward(hi_frame_.begin(), hi_frame_.begin() + long(n), hi_frame_.begin() + long(n + off));
            std::fill(hi_frame_.begin(), hi_frame_.begin() + long(off), 0u);
        }
    }
    // A list that starts at the buffer's second line (Virtuoso): up a line.
    if (display_top_ < 0) {
        std::copy(frame_.begin() + kWidth, frame_.begin() + size_t(lines) * kWidth, frame_.begin());
        std::fill(frame_.begin() + size_t(lines - 1) * kWidth, frame_.begin() + size_t(lines) * kWidth, 0u);
        if (scale_ > 1 && !hi_frame_.empty()) {
            const size_t row = size_t(kWidth) * scale_ * scale_, end = row * size_t(lines);
            std::copy(hi_frame_.begin() + long(row), hi_frame_.begin() + long(end), hi_frame_.begin());
            std::fill(hi_frame_.begin() + long(end - row), hi_frame_.begin() + long(end), 0u);
        }
    }
    // Lines shown from other memory (see set_display_strips): Real Doom's
    // episode film shows its last 40 lines from a strip of their own. Drawn
    // at 1x, and in blocks into the finer picture.
    for (const auto& st : strips_) {
        const int y0 = int(st[0]), n = int(st[1]);
        const uint32_t base = st[2];
        for (int k = 0; k < n; ++k) {
            const int y = y0 + k;
            if (y < 0 || y >= int(kHeight)) continue;
            const uint32_t l = uint32_t(k) + ((base & 2) ? 1 : 0);      // a strip may start on a pair's second line
            const uint32_t at = (base & ~2u) + (l >> 1) * kWidth * 4 + ((l & 1) ? 2 : 0);
            if (base == 0 || at >= kRamEnd || at + (kWidth - 1) * 4 + 2 > kRamEnd) continue;
            for (int x = 0; x < kWidth; ++x) {
                const uint8_t* p = &mem_.ram[at + uint32_t(x) * 4];
                frame_[size_t(y) * kWidth + size_t(x)] = display_pixel(uint32_t(p[0]) << 8 | p[1], y, clut_, bg_);
            }
            if (scale_ > 1 && !hi_frame_.empty()) {
                const int s = scale_; const size_t W = size_t(kWidth) * s;
                for (int dy = 0; dy < s; ++dy) {
                    uint32_t* d = &hi_frame_[(size_t(y) * s + dy) * W];
                    for (int x = 0; x < kWidth; ++x) for (int dx = 0; dx < s; ++dx) d[size_t(x) * s + dx] = frame_[size_t(y) * kWidth + size_t(x)];
                }
            }
        }
    }
    return frame_.data();
}

// in (iw x ih, XRGB) shrunk or enlarged to out (ow x oh): each output pixel is
// the average of the input area it covers, so 384 -> 320 keeps thin lines and
// text readable instead of dropping every sixth column.
static void area_resize(const uint32_t* in, int iw, int ih, uint32_t* out, int ow, int oh) {
    // Per output column (and row): the input pixels it covers, with weights.
    struct Tap { int first, count; float w[4]; };
    auto taps = [](int in_n, int out_n) {
        std::vector<Tap> t(static_cast<size_t>(out_n));
        const double step = double(in_n) / out_n;
        for (int o = 0; o < out_n; ++o) {
            const double a = o * step, b = a + step;
            Tap& k = t[size_t(o)];
            k.first = int(a); k.count = 0;
            double total = 0;
            for (int i = k.first; i < in_n && i < b && k.count < 4; ++i) {
                const double cover = std::min<double>(b, i + 1) - std::max<double>(a, i);
                if (cover <= 0) continue;
                if (k.count == 0) k.first = i;
                k.w[k.count++] = float(cover);
                total += cover;
            }
            if (k.count == 0) { k.first = std::min(int(a), in_n - 1); k.count = 1; k.w[0] = 1; total = 1; }
            for (int j = 0; j < k.count; ++j) k.w[j] = float(k.w[j] / total);
        }
        return t;
    };
    const std::vector<Tap> tx = taps(iw, ow), ty = taps(ih, oh);
    std::vector<float> row(size_t(iw) * 3);
    for (int oy = 0; oy < oh; ++oy) {
        const Tap& v = ty[size_t(oy)];
        std::fill(row.begin(), row.end(), 0.0f);
        for (int j = 0; j < v.count; ++j) {
            const uint32_t* src = in + size_t(v.first + j) * iw;
            const float w = v.w[j];
            for (int x = 0; x < iw; ++x) {
                const uint32_t p = src[x];
                row[size_t(x) * 3]     += w * float((p >> 16) & 0xFF);
                row[size_t(x) * 3 + 1] += w * float((p >> 8) & 0xFF);
                row[size_t(x) * 3 + 2] += w * float(p & 0xFF);
            }
        }
        uint32_t* dst = out + size_t(oy) * ow;
        for (int ox = 0; ox < ow; ++ox) {
            const Tap& h = tx[size_t(ox)];
            float r = 0, g = 0, b = 0;
            for (int j = 0; j < h.count; ++j) {
                const float* q = &row[size_t(h.first + j) * 3];
                r += h.w[j] * q[0]; g += h.w[j] * q[1]; b += h.w[j] * q[2];
            }
            auto c8 = [](float f) { return uint32_t(std::clamp(int(f + 0.5f), 0, 255)); };
            dst[ox] = (c8(r) << 16) | (c8(g) << 8) | c8(b);
        }
    }
}

// A screen that is not 320 wide or has more than 240 lines. On the console the
// display shows the first 320 pixels of each line (384 on a PAL machine) and
// a PAL picture has 288 lines: a 384x288 screen fills the same 4:3 picture as
// 320x240 does on NTSC, so it is shrunk by 5/6 both ways to fit the window.
// Bitmaps 384 wide are taken as PAL screens; a wider one (512, 640, 1024: a
// game drawing into part of a big buffer) shows its left 320 pixels as is.
const uint32_t* Gfx::scan_out_resized() {
    const int stride = std::clamp(display_width_, 1, 1280);
    const bool pal = stride == kPalWidth || display_lines_ > kHeight || display_field_ > kHeight;
    const int vis_w = std::min(stride, pal ? int(kPalWidth) : int(kWidth));
    const int lines = std::clamp(display_lines_, 1, pal ? int(kPalHeight) : int(kHeight));
    const int frame_lines = pal ? kPalHeight : kHeight;           // the lines that fill the picture
    const uint32_t bytes = uint32_t(stride) * uint32_t((lines + 1) / 2) * 4;
    if (display_addr_ == 0 || display_addr_ >= kRamEnd || display_addr_ > kRamEnd - bytes) { scale_up(-1, kHeight); return frame_.data(); }
    const uint8_t* src = &mem_.ram[display_addr_];
    wide_.assign(size_t(vis_w) * frame_lines, 0u);                // lines past the bitmap stay black
    // A short screen sits lower; -1: a list from the buffer's second line (Virtuoso), up a line.
    const int top = display_top_ < 0 ? -1 : std::clamp(display_top_, 0, frame_lines - lines);
    // The colour table has a row for each of the display list's first 240
    // lines: a 320-wide screen's lines are the list's own.
    auto clut_row = [&](int y) {
        if (stride == kWidth) return clut_line(y, top);
        const int t240 = std::max(top, 0) * kHeight / frame_lines;
        return clut_line((y + std::max(top, 0)) * kHeight / frame_lines - t240, t240);
    };
    for (int y = top < 0 ? 1 : 0; y < lines; ++y) {
        const int clut_y = clut_row(y);
        for (int x = 0; x < vis_w; ++x) {
            uint32_t pix;
            if (lrform) {
                const uint32_t word = load_be32(src + (size_t(y >> 1) * stride + x) * 4);
                pix = (y & 1) ? (word & 0xFFFF) : (word >> 16);
            } else {
                const uint8_t* p = src + (size_t(y) * stride + x) * 2;
                pix = (uint32_t(p[0]) << 8) | p[1];
            }
            wide_[size_t(y + top) * vis_w + x] = display_pixel(pix, clut_y, clut_, bg_);
        }
    }
    if (vis_w == kWidth && frame_lines == kHeight) std::copy(wide_.begin(), wide_.end(), frame_.begin());
    else area_resize(wide_.data(), vis_w, frame_lines, frame_.data(), kWidth, kHeight);
    // At 2x-4x a screen the cels drew into has its finer picture too (a PAL disc's
    // 384x288 screen: Killing Time's European disc, now run as PAL). It was only the
    // 1x picture enlarged: no finer cels, no HD pack, blocks when still and smoothed
    // when moving. Now its shadow, shrunk to the window's picture the same way.
    // TDORT_OLD_PAL_SHADOW=1: the 1x picture enlarged, as before.
    static const bool old_pal = std::getenv("TDORT_OLD_PAL_SHADOW") != nullptr;
    const int k = (!old_pal && lrform && scale_ >= 2) ? shadow_for(display_addr_, stride, lines, false) : -1;
    if (k >= 0 && shadows_[size_t(k)].w == stride) {
        hi_wait();
        Shadow& sh = shadows_[size_t(k)];
        sync(sh);
        const int s = scale_, SW = stride * s, VW = vis_w * s, VH = frame_lines * s;
        const bool has_clut = clut_.size() >= size_t(kHeight) * 32;
        if (!has_clut && rgb_lut_.empty()) {
            rgb_lut_.resize(65536);
            for (uint32_t v = 0; v < 65536; ++v) rgb_lut_[v] = rgb555_to_xrgb(v & 0x7FFF);
        }
        hi_wide_.assign(size_t(VW) * size_t(VH), 0u);
        const int hl = std::min(lines, sh.h) * s;
        for (int Y = top < 0 ? s : 0; Y < hl; ++Y) {
            const uint16_t* row = &sh.hi[size_t(Y) * SW];
            uint32_t* out = &hi_wide_[size_t(Y + top * s) * VW];
            const int cy = clut_row(Y / s);
            if (!has_clut) for (int X = 0; X < VW; ++X) out[X] = row[X] ? rgb_lut_[row[X]] : bg_;
            else for (int X = 0; X < VW; ++X) out[X] = display_pixel(row[X], cy, clut_, bg_);
        }
        hi_frame_.resize(size_t(kWidth) * s * size_t(kHeight) * s);
        // Shrunk in bands, a few threads at 3x-4x.
        const int OH = kHeight * s, nt = s >= 3 ? std::clamp(int(std::thread::hardware_concurrency()), 1, 4) : 1;
        auto band = [&](int b) {
            // whole output rows [o0, o1) from input rows [i0, i1): bands cut where both meet
            const int o0 = OH * b / nt, o1 = OH * (b + 1) / nt;
            const int i0 = int(int64_t(o0) * VH / OH), i1 = int((int64_t(o1) * VH + OH - 1) / OH);
            std::vector<uint32_t> part(size_t(kWidth) * s * size_t(o1 - o0));
            area_resize(&hi_wide_[size_t(i0) * VW], VW, i1 - i0, part.data(), kWidth * s, o1 - o0);
            std::copy(part.begin(), part.end(), hi_frame_.begin() + long(o0) * kWidth * s);
        };
        FrameBands::run(nt, band);
        return frame_.data();
    }
    // No finer picture: the 1x picture enlarged.
    scale_up(-1, kHeight);
    return frame_.data();
}

// One row of a cel, as the corner engine walked it: each pixel's corners are
// affine in its column, so the row is stored once and its pixels as 8 bytes
// each; the workers rebuild every pixel's quad exactly as fill_quad saw it.
struct HiRow {
    int64_t ox, oy, hx, hy, nox, noy, nhx, nhy;   // corner engine, 12.20
    int32_t gx, gy;                       // clip origin, 16.16
    int16_t clip_x, clip_y, clip_w, clip_h;
    uint32_t pixc, flags;
    uint32_t first, count;                // pixels in HiPool::pix
    uint8_t scale;
    // HD texture pack: the cel's replacement, this row's number in the cel and
    // the cel's size in its own pixels (the replacement covers all of it).
    const HdTex* tex = nullptr;
    uint16_t tex_row = 0, tex_w = 1, tex_h = 1;
    uint16_t tex_k[3] = {256, 256, 256};  // shading of the replacement per channel, in 256ths
};
struct HiPix { uint16_t col, color; uint8_t bits, amv_r, amv_g, amv_b; };   // bits: 1 pmode, 2 msb, 4-8 b0

// ---- hi-res shadows -----------------------------------------------------------

// The out_frame() picture at scale 2..4: the shadow k of the display buffer
// (-1: none), else the 1x picture enlarged.
void Gfx::scale_up(int k, int lines) {
    if (scale_ <= 1) return;
    hi_wait();
    const int s = scale_, W = kWidth * s;
    hi_frame_.resize(size_t(W) * kHeight * s);
    if (k >= 0) {
        Shadow& sh = shadows_[size_t(k)];
        sync(sh);
        const int hl = std::min(lines, sh.h) * s;
        const bool has_clut = clut_.size() >= size_t(kHeight) * 32;
        if (!has_clut && rgb_lut_.empty()) {
            rgb_lut_.resize(65536);
            for (uint32_t v = 0; v < 65536; ++v) rgb_lut_[v] = rgb555_to_xrgb(v & 0x7FFF);
        }
        const int top_line = display_top_ < 0 ? -1 : std::clamp(display_top_, 0, int(kHeight) - lines);
        auto rows = [&](int y0, int y1) {
            for (int Y = y0; Y < y1; ++Y) {
                const uint16_t* row = &sh.hi[size_t(Y) * W];
                uint32_t* out = &hi_frame_[size_t(Y) * W];
                if (!has_clut) for (int X = 0; X < W; ++X) out[X] = row[X] ? rgb_lut_[row[X]] : bg_;
                else for (int X = 0; X < W; ++X) out[X] = display_pixel(row[X], clut_line(Y / s, top_line), clut_, bg_);
            }
        };
        // Split over a few threads when the picture is big (3x, 4x).
        const int nt = size_t(W) * size_t(hl) >= 600000 ? std::clamp(int(std::thread::hardware_concurrency()), 1, 4) : 1;
        FrameBands::run(nt, [&](int i) { rows(hl * i / nt, hl * (i + 1) / nt); });
        std::fill(hi_frame_.begin() + long(hl) * W, hi_frame_.end(), 0u);
    } else {                          // nothing drawn by cels: the 1x picture, enlarged
        // A movie the game decodes straight into the screen (Killing Time's EZFlix intro:
        // no cels at all) is enlarged smoothly while it plays, like a big area a game
        // writes into a cel-drawn screen (sync). Moving: a big, dense change from the last
        // picture (as there); kept for a second after the last one, as a 15 fps movie
        // shows each frame twice and the picture mustn't flicker between the two looks.
        static const bool old_blocks = std::getenv("TDORT_OLD_PIXEL_BLOCKS") != nullptr;
        bool smooth = false, moving = false;
        if (s <= 8) {
            const size_t n = size_t(kWidth) * size_t(lines);
            if (plain_prev_.size() == n) {
                int bx0 = kWidth, by0 = lines, bx1 = 0, by1 = 0;
                size_t changed = 0; bool one_colour = true; uint32_t first = 0;
                for (int y = 0; y < lines; ++y)
                    for (int x = 0; x < kWidth; ++x) {
                        const size_t i = size_t(y) * kWidth + size_t(x);
                        if (frame_[i] == plain_prev_[i]) continue;
                        if (changed == 0) first = frame_[i]; else if (frame_[i] != first) one_colour = false;
                        ++changed;
                        bx0 = std::min(bx0, x); bx1 = std::max(bx1, x + 1); by0 = std::min(by0, y); by1 = std::max(by1, y + 1);
                    }
                if (!one_colour && changed >= 3000 && changed * 2 >= size_t(bx1 - bx0) * size_t(by1 - by0))
                    plain_moving_until_ = frame_no_ + 60;
            }
            plain_prev_.assign(frame_.begin(), frame_.begin() + long(n));
            moving = frame_no_ <= plain_moving_until_;
            smooth = moving && !old_blocks && smooth_on;
        }
        // Upscaled video, whole screens (hd_textures.h): while a film plays (Killing Time's
        // intro), collecting saves each screen to textures\video\screen\dump, and a screen
        // with an upscaled version in textures\video\screen is shown as that.
        // TDORT_OLD_VIDEO_PACK=1: neither.
        static const bool old_vpack = std::getenv("TDORT_OLD_VIDEO_PACK") != nullptr;
        if (moving && hd_ && !old_vpack) {
            const size_t n = size_t(kWidth) * size_t(lines);
            uint64_t key = 1469598103934665603ull ^ uint64_t(lines);
            for (size_t i = 0; i < n; ++i) key = (key ^ (frame_[i] & 0xFFFFFFu)) * 1099511628211ull;
            if (hd_->want_video_dump(key, true)) {
                std::vector<uint32_t> img(n);
                for (size_t i = 0; i < n; ++i) img[i] = 0xFF000000u | (frame_[i] & 0xFFFFFFu);
                hd_->video_dump(key, img, kWidth, lines, true);
            }
            if (hd_->has_video_pack(true)) {
                if (std::shared_ptr<const HdTex> t = hd_->find_video(key, true); t && !t->argb.empty()) {
                    const int H = lines * s;
                    for (int Y = 0; Y < H; ++Y) {
                        const uint32_t* in = &t->argb[size_t(int64_t(Y) * t->h / H) * size_t(t->w)];
                        uint32_t* out = &hi_frame_[size_t(Y) * W];
                        if (t->w == W) for (int X = 0; X < W; ++X) out[X] = in[X] & 0xFFFFFFu;
                        else for (int X = 0; X < W; ++X) out[X] = in[int64_t(X) * t->w / W] & 0xFFFFFFu;
                    }
                    std::fill(hi_frame_.begin() + long(H) * W, hi_frame_.end(), 0u);
                    ++hd_->screen_hd;
                    return;
                }
                ++hd_->screen_plain;
            }
        }
        if (smooth) {
            const uint32_t* src = frame_.data();
            std::vector<uint32_t> blended;
            if (avg_) {                   // the display's averaging (see smooth_area)
                blended.resize(size_t(kWidth) * size_t(lines));
                blend_avg(frame_.data(), kWidth, lines, avg_, blended.data());
                src = blended.data();
            }
            smooth_xrgb(src, kWidth, lines, s, hi_frame_.data());
            std::fill(hi_frame_.begin() + long(lines) * s * W, hi_frame_.end(), 0u);
            ++smooth_frames; smooth_pixels += size_t(kWidth) * size_t(lines);
            return;
        }
        for (int Y = 0; Y < kHeight * s; ++Y) {
            const uint32_t* in = &frame_[size_t(Y / s) * kWidth];
            uint32_t* out = &hi_frame_[size_t(Y) * W];
            for (int X = 0; X < W; ++X) out[X] = in[X / s];
        }
    }
}

// The console display's averaging (EnableHAvg / EnableVAvg) on an XRGB picture:
// each pixel blended 1-2-1 with its neighbours across (avg 1) and / or down (2).
void Gfx::blend_avg(const uint32_t* in, int w, int h, int avg, uint32_t* out) {
    const int wx[3] = {(avg & 1) ? 1 : 0, (avg & 1) ? 2 : 4, (avg & 1) ? 1 : 0};
    const int wy[3] = {(avg & 2) ? 1 : 0, (avg & 2) ? 2 : 4, (avg & 2) ? 1 : 0};
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            int R = 0, G = 0, B = 0;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    const int wt = wx[dx + 1] * wy[dy + 1];
                    if (!wt) continue;
                    const uint32_t p = in[size_t(std::clamp(y + dy, 0, h - 1)) * size_t(w) + size_t(std::clamp(x + dx, 0, w - 1))];
                    R += wt * int((p >> 16) & 255); G += wt * int((p >> 8) & 255); B += wt * int(p & 255);
                }
            out[size_t(y) * size_t(w) + size_t(x)] = uint32_t(((R + 8) >> 4) << 16 | ((G + 8) >> 4) << 8 | ((B + 8) >> 4));
        }
}

// The whole 1x picture (XRGB) enlarged s times with Catmull-Rom bicubic (as
// smooth_area), across then down, in bands on up to 4 cores.
void Gfx::smooth_xrgb(const uint32_t* in, int w, int h, int s, uint32_t* out) {
    struct Phase { int base; int wt[4]; };
    Phase ph[8];
    for (int i = 0; i < s; ++i) {
        const double t = (i + 0.5) / s - 0.5;
        const int b = int(std::floor(t));
        const double f = t - b;
        const double c[4] = { (-f * f * f + 2 * f * f - f) / 2, (3 * f * f * f - 5 * f * f + 2) / 2,
                              (-3 * f * f * f + 4 * f * f + f) / 2, (f * f * f - f * f) / 2 };
        ph[i].base = b;
        int sum = 0;
        for (int k = 0; k < 4; ++k) { ph[i].wt[k] = int(std::lround(c[k] * 256)); sum += ph[i].wt[k]; }
        ph[i].wt[1] += 256 - sum;
    }
    const int W = w * s;
    // Across, for every source row: W values per channel, x256.
    std::vector<int32_t> tmp(size_t(h) * size_t(W) * 3);
    auto across = [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y) {
            const uint32_t* row = in + size_t(y) * size_t(w);
            int32_t* o = &tmp[size_t(y) * size_t(W) * 3];
            for (int x = 0; x < w; ++x)
                for (int i = 0; i < s; ++i) {
                    int32_t R = 0, G = 0, B = 0;
                    for (int k = 0; k < 4; ++k) {
                        const uint32_t p = row[std::clamp(x + ph[i].base - 1 + k, 0, w - 1)];
                        const int wt = ph[i].wt[k];
                        R += wt * int32_t((p >> 16) & 255); G += wt * int32_t((p >> 8) & 255); B += wt * int32_t(p & 255);
                    }
                    *o++ = R; *o++ = G; *o++ = B;
                }
        }
    };
    auto down = [&](int Y0, int Y1) {
        for (int Y = Y0; Y < Y1; ++Y) {
            const int y = Y / s, j = Y % s;
            uint32_t* d = out + size_t(Y) * size_t(W);
            const int32_t* r[4];
            for (int k = 0; k < 4; ++k) r[k] = &tmp[size_t(std::clamp(y + ph[j].base - 1 + k, 0, h - 1)) * size_t(W) * 3];
            for (int X = 0; X < W; ++X) {
                int32_t R = 0, G = 0, B = 0;
                for (int k = 0; k < 4; ++k) {
                    const int32_t* t = r[k] + size_t(X) * 3; const int wt = ph[j].wt[k];
                    R += wt * t[0]; G += wt * t[1]; B += wt * t[2];
                }
                auto c8 = [](int32_t v) { return uint32_t(std::clamp((v + 32768) >> 16, 0, 255)); };
                d[X] = (c8(R) << 16) | (c8(G) << 8) | c8(B);
            }
        }
    };
    const int nt = std::clamp(int(std::thread::hardware_concurrency()), 1, 4);
    auto run = [&](auto f, int n) {
        if (nt <= 1) { f(0, n); return; }
        FrameBands::run(nt, [&](int i) { f(n * i / nt, n * (i + 1) / nt); });
    };
    run(across, h);
    run(down, h * s);
}


void Gfx::set_scale(int s) {
    s = std::clamp(s, 1, 4);
    if (s == scale_) return;
    scale_ = s;
    drop_shadows();
    hi_frame_.clear();
}

int Gfx::shadow_for(uint32_t buffer, int w, int h, bool create) {
    for (size_t i = 0; i < shadows_.size(); ++i) {
        Shadow& sh = shadows_[i];
        if (sh.buffer == buffer && sh.w == w && sh.h >= h) { sh.used = ++use_clock_; return int(i); }
    }
    if (!create) return -1;
    // Screens only: small bitmaps are textures drawn into, gaining nothing.
    if (scale_ < 2 || !lrform || w < 256 || h < 200 || w > 1280 || h > 960) return -1;
    hi_wait();                            // shadows may move or go below
    const uint32_t bytes = uint32_t(w) * uint32_t((h + 1) / 2) * 4;
    if (buffer == 0 || buffer >= kRamEnd || bytes > kRamEnd - buffer) return -1;
    // A bitmap overlapping a shadowed one replaces it (a game re-using memory).
    for (size_t i = 0; i < shadows_.size();) {
        const Shadow& o = shadows_[i];
        if (buffer < o.buffer + o.ref.size() && o.buffer < buffer + bytes) shadows_.erase(shadows_.begin() + long(i));
        else ++i;
    }
    constexpr size_t kMaxShadows = 6;
    if (shadows_.size() >= kMaxShadows) {
        size_t lru = 0;
        for (size_t i = 1; i < shadows_.size(); ++i) if (shadows_[i].used < shadows_[lru].used) lru = i;
        shadows_.erase(shadows_.begin() + long(lru));
    }
    Shadow sh;
    sh.buffer = buffer; sh.w = w; sh.h = h; sh.used = ++use_clock_;
    sh.hi.assign(size_t(w) * scale_ * size_t(h) * scale_, 0);
    sh.ref.assign(bytes, 0);
    // Every pixel differs from the reference: the first sync copies them all.
    for (uint32_t i = 0; i < bytes; ++i) sh.ref[i] = uint8_t(~mem_.ram[buffer + i]);
    shadows_.push_back(std::move(sh));
    return int(shadows_.size() - 1);
}

// Pixels the cel engine did not write since it last looked: copy them from
// the bitmap into the shadow, each as a scale x scale block. When much of the
// bitmap changed (the game cleared or redrew the screen) the whole shadow is
// taken from it, so edges drawn in the shadow alone do not linger on pixels
// the game happened to rewrite with the same value.
// Pictures a game writes itself, pixel by pixel (a movie frame, a picture it
// decodes), come to the finer picture enlarged smoothly: Catmull-Rom bicubic,
// done across then down. Each changed 1x pixel's s x s block is computed from
// the 4x4 pixels around it (the bitmap's own pixels, edges repeated); only
// the changed pixels' blocks are written, so finer cel drawing beside them
// stays. Bit 15 (the P-mode bit) is the pixel's own.
static inline uint16_t px_at(const uint8_t* m, int w, int h, int x, int y) {
    x = std::clamp(x, 0, w - 1); y = std::clamp(y, 0, h - 1);
    const uint8_t* a = m + (size_t(y >> 1) * size_t(w) + size_t(x)) * 4 + ((y & 1) ? 2 : 0);
    return uint16_t((a[0] << 8) | a[1]);
}
// avg: the display's averaging the game turned on (1 across, 2 down; Road Rash): each
// source pixel is first blended 1-2-1 with its neighbours that way, as the console's
// display does, which takes out the dither its movies are made with.
static void smooth_area(const uint8_t* m, const uint8_t* ref, int w, int h, int s, uint16_t* hi,
                        int x0, int y0, int x1, int y1, int avg) {
    // Weights per sub-pixel phase: output i of a pixel sits at x + (i + 0.5)/s - 0.5.
    struct Phase { int base; int wt[4]; };
    Phase ph[8];
    for (int i = 0; i < s; ++i) {
        const double t = (i + 0.5) / s - 0.5;
        const int b = int(std::floor(t));
        const double f = t - b;
        const double c[4] = { (-f * f * f + 2 * f * f - f) / 2, (3 * f * f * f - 5 * f * f + 2) / 2,
                              (-3 * f * f * f + 4 * f * f + f) / 2, (f * f * f - f * f) / 2 };
        ph[i].base = b;
        int sum = 0;
        for (int k = 0; k < 4; ++k) { ph[i].wt[k] = int(std::lround(c[k] * 256)); sum += ph[i].wt[k]; }
        ph[i].wt[1] += 256 - sum;          // exactly 1.0
    }
    const int W = w * s, bw = x1 - x0, rows = (y1 - y0) + 4;   // rows y0-2 .. y1+1
    // The source pixels the area needs (columns x0-2 .. x1+1), x16, averaged if the display does.
    const int sw = bw + 4;
    std::vector<int32_t> src(size_t(rows) * size_t(sw) * 3);
    const int wx[3] = {(avg & 1) ? 1 : 0, (avg & 1) ? 2 : 4, (avg & 1) ? 1 : 0};
    const int wy[3] = {(avg & 2) ? 1 : 0, (avg & 2) ? 2 : 4, (avg & 2) ? 1 : 0};
    for (int r = 0; r < rows; ++r) {
        const int y = y0 - 2 + r;
        int32_t* o = &src[size_t(r) * size_t(sw) * 3];
        for (int c = 0; c < sw; ++c) {
            const int x = x0 - 2 + c;
            int32_t R = 0, G = 0, B = 0;
            for (int dy = -1; dy <= 1; ++dy) {
                if (!wy[dy + 1]) continue;
                for (int dx = -1; dx <= 1; ++dx) {
                    if (!wx[dx + 1]) continue;
                    const uint16_t p = px_at(m, w, h, x + dx, y + dy);
                    const int wt = wx[dx + 1] * wy[dy + 1];
                    R += wt * ((p >> 10) & 31); G += wt * ((p >> 5) & 31); B += wt * (p & 31);
                }
            }
            *o++ = R; *o++ = G; *o++ = B;
        }
    }
    // Across: each source row in [y0-2, y1+2) -> (bw*s) values per channel, x256 x16.
    std::vector<int32_t> tmp(size_t(rows) * size_t(bw) * size_t(s) * 3);
    for (int r = 0; r < rows; ++r) {
        const int32_t* sr = &src[size_t(r) * size_t(sw) * 3];
        int32_t* o = &tmp[size_t(r) * size_t(bw) * size_t(s) * 3];
        for (int x = x0; x < x1; ++x)
            for (int i = 0; i < s; ++i) {
                int32_t R = 0, G = 0, B = 0;
                for (int k = 0; k < 4; ++k) {
                    // source column x + base - 1 + k, kept inside the picture like px_at
                    const int sx = std::clamp(x + ph[i].base - 1 + k, 0, w - 1) - (x0 - 2);
                    const int32_t* q = &sr[size_t(std::clamp(sx, 0, sw - 1)) * 3];
                    const int wt = ph[i].wt[k];
                    R += wt * q[0]; G += wt * q[1]; B += wt * q[2];
                }
                *o++ = R; *o++ = G; *o++ = B;
            }
    }
    // Down, for the changed pixels' blocks only.
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x) {
            const size_t off = (size_t(y >> 1) * size_t(w) + size_t(x)) * 4 + ((y & 1) ? 2 : 0);
            if (m[off] == ref[off] && m[off + 1] == ref[off + 1]) continue;
            const uint16_t own = uint16_t((m[off] << 8) | m[off + 1]);
            for (int j = 0; j < s; ++j) {
                const int r0 = (y + ph[j].base - 1) - (y0 - 2);
                uint16_t* d = &hi[size_t(y * s + j) * size_t(W) + size_t(x) * s];
                for (int i = 0; i < s; ++i) {
                    int32_t R = 0, G = 0, B = 0;
                    for (int k = 0; k < 4; ++k) {
                        const int32_t* t = &tmp[(size_t(r0 + k) * size_t(bw) * size_t(s) + size_t(x - x0) * s + i) * 3];
                        const int wt = ph[j].wt[k];
                        R += wt * t[0]; G += wt * t[1]; B += wt * t[2];
                    }
                    auto c5 = [](int32_t v) { return uint16_t(std::clamp((v + (1 << 19)) >> 20, 0, 31)); };
                    d[i] = uint16_t((own & 0x8000) | (c5(R) << 10) | (c5(G) << 5) | c5(B));
                }
            }
        }
}

void Gfx::sync(Shadow& sh) {
    const uint8_t* m = &mem_.ram[sh.buffer];
    const size_t n = sh.ref.size();
    if (std::memcmp(m, sh.ref.data(), n) == 0) return;
    hi_wait();                            // queued drawing lands first
    const size_t words = n / 4;
    size_t changed = 0;
    // The changed pixels: how many, and the box around them (for the smooth enlargement).
    int bx0 = sh.w, by0 = sh.h, bx1 = 0, by1 = 0;
    size_t changed_px = 0;
    bool one_colour = true;               // a clear: blocks give the same picture, for free
    uint16_t first = 0;
    for (size_t k = 0; k < words; ++k) {
        uint32_t p, q;
        std::memcpy(&p, m + k * 4, 4); std::memcpy(&q, &sh.ref[k * 4], 4);
        if (p == q) continue;
        ++changed;
        const int x = int(k % size_t(sh.w)), y = int(k / size_t(sh.w)) * 2;
        const uint8_t* a = m + k * 4; const uint8_t* r = &sh.ref[k * 4];
        for (int half = 0; half < 2; ++half) {
            if (a[half * 2] == r[half * 2] && a[half * 2 + 1] == r[half * 2 + 1]) continue;
            const int yy = y + half;
            if (yy >= sh.h) continue;
            const uint16_t v = uint16_t((a[half * 2] << 8) | a[half * 2 + 1]);
            if (changed_px == 0) first = v; else if (v != first) one_colour = false;
            ++changed_px;
            bx0 = std::min(bx0, x); bx1 = std::max(bx1, x + 1); by0 = std::min(by0, yy); by1 = std::max(by1, yy + 1);
        }
    }
    const bool full = changed * 4 > words;
    const int s = scale_, W = sh.w * s;
    // A big, dense area rewritten at once (a movie frame, a decoded picture: at least
    // 3000 pixels filling at least half their box) is enlarged smoothly; small writes
    // (text, a few dots) stay sharp blocks. TDORT_OLD_PIXEL_BLOCKS=1: blocks always.
    static const bool old_blocks = std::getenv("TDORT_OLD_PIXEL_BLOCKS") != nullptr;
    if (!old_blocks && smooth_on && !one_colour && s >= 2 && s <= 8 && changed_px >= 3000 &&
        changed_px * 2 >= size_t(bx1 - bx0) * size_t(by1 - by0)) {
        // In bands on several cores (about 10 ms for a full screen at 4x on one).
        const int bands = std::clamp(int(std::thread::hardware_concurrency()), 1, 4);
        const int rows = by1 - by0;
        if (bands > 1 && rows >= 32) {
            FrameBands::run(bands, [&](int b) {
                const int ya = by0 + rows * b / bands, yb = by0 + rows * (b + 1) / bands;
                if (ya < yb) smooth_area(m, sh.ref.data(), sh.w, sh.h, s, sh.hi.data(), bx0, ya, bx1, yb, avg_);
            });
        } else {
            smooth_area(m, sh.ref.data(), sh.w, sh.h, s, sh.hi.data(), bx0, by0, bx1, by1, avg_);
        }
        ++smooth_frames; smooth_pixels += changed_px;
        std::memcpy(sh.ref.data(), m, n);
        return;
    }
    auto block = [&](int x, int y, uint16_t v) {
        if (y >= sh.h) return;
        for (int dy = 0; dy < s; ++dy) {
            uint16_t* d = &sh.hi[size_t(y * s + dy) * W + size_t(x) * s];
            for (int dx = 0; dx < s; ++dx) d[dx] = v;
        }
    };
    for (size_t k = 0; k < words; ++k) {
        const uint8_t* a = m + k * 4;
        const uint8_t* r = &sh.ref[k * 4];
        if (!full && std::memcmp(a, r, 4) == 0) continue;
        const int x = int(k % size_t(sh.w)), y = int(k / size_t(sh.w)) * 2;
        if (full || a[0] != r[0] || a[1] != r[1]) block(x, y, uint16_t((a[0] << 8) | a[1]));
        if (full || a[2] != r[2] || a[3] != r[3]) block(x, y + 1, uint16_t((a[2] << 8) | a[3]));
    }
    std::memcpy(sh.ref.data(), m, n);
}

void Gfx::note_write(uint32_t addr, uint32_t len) {
    for (Shadow& sh : shadows_) {
        const uint64_t a = std::max<uint64_t>(addr, sh.buffer);
        const uint64_t b = std::min<uint64_t>(uint64_t(addr) + len, uint64_t(sh.buffer) + sh.ref.size());
        for (uint64_t i = a; i < b; ++i) sh.ref[i - sh.buffer] = uint8_t(~mem_.ram[i]);
    }
}

// ---- drawing the shadows on worker threads --------------------------------
// Each quad for a shadow becomes a command; commands are handed to worker
// threads in batches (at the end of each DrawCels), and each worker draws the
// rows of every batch that belong to it (stripes of 8 game lines, dealt out in turn),
// in order. So the finer picture is drawn on other cores while the game runs
// on, and the result is the same as drawing it here. The game's thread waits
// for them only before it reads or changes a shadow (scan-out, copying pixels
// the game wrote, dropping shadows). TDORT_HI_THREADS=n: n workers (0 = draw
// on the game's thread).

struct HiCmd {
    int32_t x[4], y[4];                   // corners, 16.16 on the 1x grid
    int16_t clip_x, clip_y, clip_w, clip_h;   // the bitmap's clip window (1x)
    uint8_t scale;
    Gfx::PixelState px;
    uint32_t pixc, flags;
};


static void hi_raster(const HiCmd& c, uint16_t* hi, int W, int H, int w, int T) {
    const int s = c.scale;
    const int cx0 = std::max(0, c.clip_x * s), cy0 = std::max(0, c.clip_y * s);
    const int cx1 = std::min(W, (c.clip_x + c.clip_w) * s), cy1 = std::min(H, (c.clip_y + c.clip_h) * s);
    if (cx0 >= cx1 || cy0 >= cy1) return;
    int64_t X[4], Y[4];
    for (int i = 0; i < 4; ++i) { X[i] = int64_t(c.x[i]) * s; Y[i] = int64_t(c.y[i]) * s; }
    const int64_t miny = std::min({Y[0], Y[1], Y[2], Y[3]}), maxy = std::max({Y[0], Y[1], Y[2], Y[3]});
    const int ymin = int(std::clamp<int64_t>(miny >> 16, cy0, cy1)), ymax = int(std::clamp<int64_t>((maxy >> 16) + 1, cy0, cy1));
    if (ymin >= ymax) return;
    if (T > 1) {                          // none of this worker's stripes in [ymin, ymax)?
        bool any = false;
        for (int yy = ymin; yy < ymax && !any; yy = (yy | 7) + 1) any = ((yy >> 3) % T) == w;
        if (!any) return;
    }
    const uint32_t ctl = c.px.pmode ? (c.pixc >> 16) & 0xFFFF : c.pixc & 0xFFFF;
    const bool needs_fb = (ctl & 0x8000) || ((ctl >> 6) & 3) == 2;
    const uint16_t flat = needs_fb ? 0 : Gfx::process_state(c.px, 0, c.pixc, c.flags);
    auto row_ok = [&](int yy) { return T <= 1 || ((yy >> 3) % T) == w; };
    auto put = [&](int xx, int yy) {
        uint16_t& d = hi[size_t(yy) * W + size_t(xx)];
        d = needs_fb ? Gfx::process_state(c.px, d, c.pixc, c.flags) : flat;
    };
    if (Y[0] == Y[1] && Y[2] == Y[3] && X[0] == X[3] && X[1] == X[2]) {
        const int64_t xa = std::min(X[0], X[1]), xb = std::max(X[0], X[1]);
        const int64_t ya = std::min(Y[0], Y[3]), yb = std::max(Y[0], Y[3]);
        const int px0 = int(std::clamp<int64_t>((xa + 0x7FFF) >> 16, cx0, cx1)), px1 = int(std::clamp<int64_t>((xb + 0x7FFF) >> 16, cx0, cx1));
        const int py0 = int(std::clamp<int64_t>((ya + 0x7FFF) >> 16, cy0, cy1)), py1 = int(std::clamp<int64_t>((yb + 0x7FFF) >> 16, cy0, cy1));
        for (int yy = py0; yy < py1; ++yy)
            if (row_ok(yy)) for (int xx = px0; xx < px1; ++xx) put(xx, yy);
        return;
    }
    const int64_t area = (X[1] - X[0]) * (Y[2] - Y[0]) - (Y[1] - Y[0]) * (X[2] - X[0]);
    const int sign = area > 0 ? 1 : -1;
    const int64_t minx = std::min({X[0], X[1], X[2], X[3]}), maxx = std::max({X[0], X[1], X[2], X[3]});
    const int bx0 = int(std::clamp<int64_t>(minx >> 16, cx0, cx1)), bx1 = int(std::clamp<int64_t>((maxx >> 16) + 1, cx0, cx1));
    const int by0 = ymin, by1 = ymax;
    // Edge functions, stepped per pixel instead of recomputed: e(x, y) >= 0
    // on the inside of every edge (multiplied by the winding's sign).
    int64_t row_e[4], dx_e[4], dy_e[4];
    const int64_t sx0 = (int64_t(bx0) << 16) + 0x8000, cy0f = (int64_t(by0) << 16) + 0x8000;
    for (int e = 0; e < 4; ++e) {
        const int f = (e + 1) & 3;
        const int64_t ex = X[f] - X[e], ey = Y[f] - Y[e];
        row_e[e] = (ex * (cy0f - Y[e]) - ey * (sx0 - X[e])) * sign;
        dx_e[e] = -ey * 65536 * sign;
        dy_e[e] = ex * 65536 * sign;
    }
    const int bw = bx1 - bx0;
    for (int yy = by0; yy < by1; ++yy) {
        if (row_ok(yy)) {
            if (bw <= 6) {                // narrow: test each pixel
                int64_t e0 = row_e[0], e1 = row_e[1], e2 = row_e[2], e3 = row_e[3];
                for (int xx = bx0; xx < bx1; ++xx) {
                    if ((e0 | e1 | e2 | e3) >= 0) put(xx, yy);
                    e0 += dx_e[0]; e1 += dx_e[1]; e2 += dx_e[2]; e3 += dx_e[3];
                }
            } else {                      // wide: the run where all four edges agree
                int64_t lo = 0, hi_k = bw - 1;
                for (int e = 0; e < 4 && lo <= hi_k; ++e) {
                    const int64_t r = row_e[e], d = dx_e[e];
                    if (d > 0) {          // r + k*d >= 0  <=>  k >= ceil(-r / d)
                        const int64_t k = r >= 0 ? -(r / d) : (-r + d - 1) / d;
                        lo = std::max(lo, k);
                    } else if (d < 0) {   // k <= floor(r / -d)
                        const int64_t D = -d;
                        const int64_t k = r >= 0 ? r / D : -((-r + D - 1) / D);
                        hi_k = std::min(hi_k, k);
                    } else if (r < 0) {
                        hi_k = -1;
                    }
                }
                for (int64_t k = lo; k <= hi_k; ++k) put(bx0 + int(k), yy);
            }
        }
        for (int e = 0; e < 4; ++e) row_e[e] += dy_e[e];
    }
}

// The pixel processor set up for one cel row and P-mode: the control
// half-word's table (or normal mode, where the result is the cel colour).
// A pixel's result for a frame buffer value is then three table reads.
struct RowBlend {
    const uint8_t* t = nullptr;
    bool direct = false, fix_black = false, slow = false, old_msb = false;
};
static void make_row_blend(RowBlend& b, uint32_t ctl, uint32_t flags);
static inline uint16_t row_blend(const RowBlend& b, const Gfx::PixelState& ps, uint16_t fb, uint32_t pixc, uint32_t flags) {
    if (b.slow) return Gfx::process_state(ps, fb, pixc, flags);
    uint16_t out;
    if (b.direct) out = ps.color;
    else {
        const uint8_t* t = b.t;
        out = uint16_t((uint32_t(t[(uint32_t(ps.amv_r < 8 ? ps.amv_r : 8) * 32 + ((ps.color >> 10) & 31)) * 32 + ((fb >> 10) & 31)]) << 10)
                     | (uint32_t(t[(uint32_t(ps.amv_g < 8 ? ps.amv_g : 8) * 32 + ((ps.color >> 5) & 31)) * 32 + ((fb >> 5) & 31)]) << 5)
                     | t[(uint32_t(ps.amv_b < 8 ? ps.amv_b : 8) * 32 + (ps.color & 31)) * 32 + (fb & 31)]);
    }
    if (out == 0 && b.fix_black) out = 0x0400;
    if (ps.msb && !b.old_msb) out |= 0x8000;
    if (ps.b0 & 2) out = uint16_t((out & ~1u) | (ps.b0 & 1));
    return out;
}
static inline int64_t min4(const int64_t* v) { int64_t a = v[0] < v[1] ? v[0] : v[1], b = v[2] < v[3] ? v[2] : v[3]; return a < b ? a : b; }
static inline int64_t max4(const int64_t* v) { int64_t a = v[0] > v[1] ? v[0] : v[1], b = v[2] > v[3] ? v[2] : v[3]; return a > b ? a : b; }

// The stripe height for a batch: workers take turns by stripes of rows. Big
// pixel quads (magnified textures) want tall stripes (8 game lines, 32 rows at
// 4x), so few quads straddle two workers and get set up twice; tiny ones (far
// textures, many texels to a pixel) rarely straddle, and short 8-row stripes
// share a crowded band of the screen among more workers. Judged from a sample
// of the batch's rows: the height of a pixel's quad, in shadow rows.
static int hi_stripe(const HiRow* rows, size_t n, int scale) {
    if (!n || scale <= 1) return 8;
    double sum = 0; int cnt = 0;
    const size_t step = std::max<size_t>(1, n / 64);
    for (size_t i = 0; i < n; i += step, ++cnt) {
        const HiRow& r = rows[i];
        const double down = std::fabs(double(r.noy - r.oy)), across = std::fabs(double(r.hy));
        sum += (down + across) * scale / 1048576.0;
    }
    return sum / cnt >= 1.0 ? 8 * scale : 8;
}

// Draws one recorded cel row into a shadow: every pixel's quad, scaled,
// filled where pixel centres are inside all four edges (as fill_quad does at
// 1x). Worker w of T draws only its own stripes. Everything that is the
// same for the whole row (clip window, pixel processor modes) is worked out
// once per row.
static void hi_raster_row(const HiRow& r, const HiPix* pix, uint16_t* hi, int W, int H, int w, int T, int stripe) {
    if (!r.count) return;
    const int s = r.scale;
    // Workers take turns by stripes of `stripe` rows (see hi_stripe).
    // Per row of the shadow: which worker owns it, and where the next stripe starts.
    thread_local std::vector<uint8_t> owner; thread_local std::vector<int32_t> next_start;
    thread_local int t_H = -1, t_stripe = -1, t_T = -1;
    if (T > 1 && (t_H != H || t_stripe != stripe || t_T != T)) {
        owner.resize(size_t(H) + 1); next_start.resize(size_t(H) + 1);
        for (int y = 0; y <= H; ++y) { owner[size_t(y)] = uint8_t((y / stripe) % T); next_start[size_t(y)] = (y / stripe + 1) * stripe; }
        t_H = H; t_stripe = stripe; t_T = T;
    }
    // Rows this cel row can touch: its outer corners bound every pixel's quad.
    if (T > 1) {
        const int64_t c0 = pix[0].col, c1 = int64_t(pix[r.count - 1].col) + 1;
        const int64_t ys[4] = {r.oy + c0 * r.hy, r.oy + c1 * r.hy, r.noy + c0 * r.nhy, r.noy + c1 * r.nhy};
        const int64_t lo = (int64_t(r.gy) + (std::min({ys[0], ys[1], ys[2], ys[3]}) >> 4)) * s;
        const int64_t hi_ = (int64_t(r.gy) + (std::max({ys[0], ys[1], ys[2], ys[3]}) >> 4)) * s;
        const int64_t y0 = std::max<int64_t>(0, (lo >> 16) - 1), y1 = std::min<int64_t>(H, (hi_ >> 16) + 2);
        bool any = false;
        for (int64_t yy = y0; yy < y1 && !any; yy = next_start[size_t(yy)]) any = owner[size_t(yy)] == w;
        if (!any) return;
    }
    const int cx0 = std::max(0, r.clip_x * s), cy0 = std::max(0, r.clip_y * s);
    const int cx1 = std::min(W, (r.clip_x + r.clip_w) * s), cy1 = std::min(H, (r.clip_y + r.clip_h) * s);
    if (cx0 >= cx1 || cy0 >= cy1) return;
    const bool acw = r.flags & 0x00040000u, accw = r.flags & 0x00020000u;
    if (!acw && !accw) return;
    bool needs_fb[2];
    RowBlend rb[2];
    for (int m = 0; m < 2; ++m) {
        const uint32_t ctl = m ? (r.pixc >> 16) & 0xFFFF : r.pixc & 0xFFFF;
        needs_fb[m] = (ctl & 0x8000) || ((ctl >> 6) & 3) == 2;
        make_row_blend(rb[m], ctl, r.flags);
    }
    // Rows (of the shadow) per column when every corner moves the same way;
    // rate is the fastest such movement (rows per column, signed).
    const bool mono = T > 1 && ((r.hy > 0 && r.nhy > 0) || (r.hy < 0 && r.nhy < 0));
    const double rate = !mono ? 0.0 : (r.hy > 0 ? double(std::max(r.hy, r.nhy)) : double(std::min(r.hy, r.nhy))) * s / 1048576.0;
    const int64_t cx0f = int64_t(cx0) << 16, cx1f = int64_t(cx1) << 16, cy0f_ = int64_t(cy0) << 16, cy1f = int64_t(cy1) << 16;
    for (uint32_t i = 0; i < r.count; ++i) {
        const HiPix& p = pix[i];
        const int64_t c0 = p.col, c1 = int64_t(p.col) + 1;
        // The rows first: a quad in another worker's stripes is dropped
        // before the rest is worked out.
        int32_t qx[4], qy[4];
        qy[0] = r.gy + int32_t((r.oy + c0 * r.hy) >> 4);   qy[1] = r.gy + int32_t((r.oy + c1 * r.hy) >> 4);
        qy[2] = r.gy + int32_t((r.noy + c1 * r.nhy) >> 4); qy[3] = r.gy + int32_t((r.noy + c0 * r.nhy) >> 4);
        int64_t X[4], Y[4];
        for (int k = 0; k < 4; ++k) Y[k] = int64_t(qy[k]) * s;
        const int64_t miny = min4(Y), maxy = max4(Y);
        if (maxy < cy0f_ - 65536 || miny >= cy1f) continue;
        const int ymin = int(std::clamp<int64_t>(miny >> 16, cy0, cy1)), ymax = int(std::clamp<int64_t>((maxy >> 16) + 1, cy0, cy1));
        if (ymin >= ymax) continue;
        if (T > 1) {                      // none of this worker's stripes in [ymin, ymax)?
            bool any = false;
            for (int yy = ymin; yy < ymax && !any; yy = next_start[size_t(yy)]) any = owner[size_t(yy)] == w;
            if (!any) {
                // A row that runs steadily down (or up) the screen, like a wall
                // drawn as tall columns, crosses every stripe: skip the columns
                // that can't reach this worker's next stripe instead of
                // working each one out. The bound is conservative (2 rows of
                // margin), so only quads that draw nothing here are skipped.
                if (mono) {
                    double k = 0;
                    if (rate > 0) {       // moving down: the next row of ours below
                        int y = ymax;
                        while (y < H && owner[size_t(y)] != w) y = next_start[size_t(y)];
                        if (y >= H) break;   // nothing of ours further down this row
                        k = (double(y) - 2.0 - double(maxy) / 65536.0) / rate;
                    } else {              // moving up: the last row of ours above
                        int y = ymin - 1;
                        while (y >= 0 && owner[size_t(y)] != w) y = (y / stripe) * stripe - 1;
                        if (y < 0) break;
                        k = (double(miny) / 65536.0 - double(y + 1) - 2.0) / -rate;
                    }
                    if (k >= 2.0) {
                        const int64_t target = int64_t(p.col) + int64_t(k);
                        while (i + 1 < r.count && int64_t(pix[i + 1].col) < target) ++i;
                    }
                }
                continue;
            }
        }
        qx[0] = r.gx + int32_t((r.ox + c0 * r.hx) >> 4);   qx[1] = r.gx + int32_t((r.ox + c1 * r.hx) >> 4);
        qx[2] = r.gx + int32_t((r.nox + c1 * r.nhx) >> 4); qx[3] = r.gx + int32_t((r.nox + c0 * r.nhx) >> 4);
        // fill_quad's face culling
        const int64_t area1 = int64_t(qx[1] - qx[0]) * (qy[2] - qy[0]) - int64_t(qy[1] - qy[0]) * (qx[2] - qx[0]);
        if (area1 == 0 || (area1 > 0 && !acw) || (area1 < 0 && !accw)) continue;
        // MARIA (see fill_quad): the one pixel the 1x picture gets, the first
        // whose centre the texel covers, drawn as that pixel's block here.
        static const bool old_maria = std::getenv("TDORT_OLD_MARIA") != nullptr;
        if ((r.flags & 0x00001000u) && !old_maria) {
            const int32_t xa = std::min({qx[0], qx[1], qx[2], qx[3]}), xb = std::max({qx[0], qx[1], qx[2], qx[3]});
            const int32_t ya = std::min({qy[0], qy[1], qy[2], qy[3]}), yb = std::max({qy[0], qy[1], qy[2], qy[3]});
            const int p0 = int((int64_t(xa) + 0x7FFF) >> 16), p1 = int((int64_t(xb) + 0x7FFF) >> 16);
            const int q0 = int((int64_t(ya) + 0x7FFF) >> 16), q1 = int((int64_t(yb) + 0x7FFF) >> 16);
            if (p0 >= p1 || q0 >= q1) continue;
            const int m = p.bits & 1;
            Gfx::PixelState ps{p.color, uint8_t(m), p.amv_r, p.amv_g, p.amv_b, (p.bits & 2) != 0, uint8_t((p.bits >> 2) & 3)};
            const uint16_t flat = needs_fb[m] ? 0 : row_blend(rb[m], ps, 0, r.pixc, r.flags);
            for (int yy = std::max(q0 * s, cy0); yy < std::min((q0 + 1) * s, cy1); ++yy) {
                if (T > 1 && owner[size_t(yy)] != w) continue;
                for (int xx = std::max(p0 * s, cx0); xx < std::min((p0 + 1) * s, cx1); ++xx) {
                    uint16_t& d = hi[size_t(yy) * W + size_t(xx)];
                    d = needs_fb[m] ? row_blend(rb[m], ps, d, r.pixc, r.flags) : flat;
                }
            }
            continue;
        }
        for (int k = 0; k < 4; ++k) X[k] = int64_t(qx[k]) * s;
        const int64_t minx = min4(X), maxx = max4(X);
        // Entirely outside the clip window: nothing to draw (the bounds below would be empty).
        if (maxx < cx0f - 65536 || minx >= cx1f) continue;
        // HD texture pack: where each finer pixel falls inside this source
        // pixel's quad (a, b in 0..1 along its column and row edges) picks the
        // spot of the replacement picture to draw there.
        // Texture coordinates are linear across the quad: u = u0 + x*dux + y*duy,
        // kept inside this source pixel's part of the picture.
        float t_u0 = 0, t_dux = 0, t_duy = 0, t_v0 = 0, t_dvx = 0, t_dvy = 0, t_ulo = 0, t_uhi = 0, t_vlo = 0, t_vhi = 0;
        const HdTex* tx = r.tex;
        if (tx) {
            const double e1x = double(X[1] - X[0]), e1y = double(Y[1] - Y[0]);
            const double e2x = double(X[3] - X[0]), e2y = double(Y[3] - Y[0]);
            const double det = e1x * e2y - e1y * e2x;
            if (det == 0) tx = nullptr;
            else {
                // a = (dx*e2y - dy*e2x)/det, b = (dy*e1x - dx*e1y)/det, with dx = x*65536 + 32768 - X0
                const double ia = e2y / det, ib = -e2x / det, ic = -e1y / det, id = e1x / det;
                const double su = double(tx->w) / r.tex_w, sv = double(tx->h) / r.tex_h;
                const double ox = 32768.0 - double(X[0]), oy = 32768.0 - double(Y[0]);
                t_dux = float(su * ia * 65536.0); t_duy = float(su * ib * 65536.0);
                t_dvx = float(sv * ic * 65536.0); t_dvy = float(sv * id * 65536.0);
                t_u0 = float(su * (double(p.col) + ia * ox + ib * oy) - 0.5);
                t_v0 = float(sv * (double(r.tex_row) + ic * ox + id * oy) - 0.5);
                t_ulo = float(su * p.col - 0.5); t_uhi = float(su * (p.col + 1) - 0.5);
                t_vlo = float(sv * r.tex_row - 0.5); t_vhi = float(sv * (r.tex_row + 1) - 0.5);
            }
        }
        // The replacement's colour at finer pixel (xx, yy), as a 3DO pixel
        // (bilinear); false: transparent there.
        static const bool hd_bilinear = std::getenv("TDORT_HD_BILINEAR") != nullptr;
        // The game's colours darker or tinted than the replacement's: the same per channel.
        const bool shaded = r.tex_k[0] != 256 || r.tex_k[1] != 256 || r.tex_k[2] != 256;
        auto shade = [&](uint16_t c) -> uint16_t {
            if (!shaded) return c;
            const uint32_t rr = std::min<uint32_t>(31, (((c >> 10) & 31u) * r.tex_k[0] + 128) >> 8);
            const uint32_t gg = std::min<uint32_t>(31, (((c >> 5) & 31u) * r.tex_k[1] + 128) >> 8);
            const uint32_t bb = std::min<uint32_t>(31, ((c & 31u) * r.tex_k[2] + 128) >> 8);
            return uint16_t((rr << 10) | (gg << 5) | bb);
        };
        // Mipmap level: about one replacement texel per finer pixel (see HdTex::mips).
        // The texels a finer pixel step covers, along the screen's x and y; the larger
        // one picks the level (nearest level, as GL_NEAREST_MIPMAP_NEAREST).
        int t_lw = 0, t_lh = 0;
        const uint16_t* t_c555 = nullptr;
        const uint32_t* t_argb = nullptr;
        float t_inv = 1.0f;
        if (tx) {
            t_lw = tx->w; t_lh = tx->h; t_c555 = tx->c555.data(); t_argb = tx->argb.data();
            if (!tx->mips.empty()) {
                const float rho = std::max(std::sqrt(t_dux * t_dux + t_dvx * t_dvx), std::sqrt(t_duy * t_duy + t_dvy * t_dvy));
                if (rho >= 1.41421356f) {
                    const int lv = std::min<int>(int(std::floor(std::log2(rho) + 0.5f)), int(tx->mips.size()));
                    const HdTex::Level& L = tx->mips[size_t(lv - 1)];
                    t_lw = L.w; t_lh = L.h; t_c555 = L.c555.data(); t_argb = L.argb.data();
                    t_inv = 1.0f / float(1 << lv);
                }
            }
        }
        auto tex_at = [&](int xx, int yy, uint16_t& out) -> bool {
            float u = std::clamp(t_u0 + float(xx) * t_dux + float(yy) * t_duy, t_ulo, t_uhi);
            float v = std::clamp(t_v0 + float(xx) * t_dvx + float(yy) * t_dvy, t_vlo, t_vhi);
            if (t_inv != 1.0f) { u = (u + 0.5f) * t_inv - 0.5f; v = (v + 0.5f) * t_inv - 0.5f; }   // into the level's texels
            if (!hd_bilinear && !tx->smooth) {   // nearest texel, already a 3DO pixel
                const int sx = std::clamp(int(u + 0.5f), 0, t_lw - 1), sy = std::clamp(int(v + 0.5f), 0, t_lh - 1);
                const uint16_t c = t_c555[size_t(sy) * size_t(t_lw) + size_t(sx)];
                if (c == 0xFFFF) return false;
                out = shade(c);
                return true;
            }
            const int x0 = int(std::floor(u)), y0 = int(std::floor(v));
            const int fx = int((u - float(x0)) * 256.0f), fy = int((v - float(y0)) * 256.0f);
            const int xa = std::clamp(x0, 0, t_lw - 1), xb = std::clamp(x0 + 1, 0, t_lw - 1);
            const int ya = std::clamp(y0, 0, t_lh - 1), yb = std::clamp(y0 + 1, 0, t_lh - 1);
            const uint32_t* row_a = &t_argb[size_t(ya) * size_t(t_lw)];
            const uint32_t* row_b = &t_argb[size_t(yb) * size_t(t_lw)];
            const uint32_t c00 = row_a[xa], c01 = row_a[xb], c10 = row_b[xa], c11 = row_b[xb];
            const int w00 = (256 - fx) * (256 - fy), w01 = fx * (256 - fy), w10 = (256 - fx) * fy, w11 = fx * fy;   // of 65536
            if (tx->opaque) {
                auto ch = [&](int sh) { return (int((c00 >> sh) & 255) * w00 + int((c01 >> sh) & 255) * w01 +
                                                int((c10 >> sh) & 255) * w10 + int((c11 >> sh) & 255) * w11) >> 19; };   // 5 bits
                out = shade(uint16_t((ch(16) << 10) | (ch(8) << 5) | ch(0)));
                return true;
            }
            const int a00 = int(c00 >> 24) * w00, a01 = int(c01 >> 24) * w01, a10 = int(c10 >> 24) * w10, a11 = int(c11 >> 24) * w11;
            const int64_t at = int64_t(a00) + a01 + a10 + a11;              // alpha, of 255 * 65536
            if (at < 128LL * 65536) return false;
            auto ch = [&](int sh) { return int((int64_t((c00 >> sh) & 255) * a00 + int64_t((c01 >> sh) & 255) * a01 +
                                                int64_t((c10 >> sh) & 255) * a10 + int64_t((c11 >> sh) & 255) * a11) / at) >> 3; };
            out = shade(uint16_t((ch(16) << 10) | (ch(8) << 5) | ch(0)));
            return true;
        };
        // Write one finer pixel: the replacement's colour through the pixel processor.
        auto put_tex = [&](uint16_t* d, int xx, int yy, const Gfx::PixelState& ps0, const RowBlend& blend) {
            uint16_t c;
            if (!tex_at(xx, yy, c)) return;
            Gfx::PixelState ps2 = ps0;
            ps2.color = c;
            d[xx] = row_blend(blend, ps2, d[xx], r.pixc, r.flags);
        };
        // A rotated or skewed quad goes row by row as at 1x (fill_quad):
        // corners cut to whole shadow pixels, both ends of each row's span
        // drawn. TDORT_OLD_QUAD_CENTRES=1: pixel centres, as before.
        static const bool old_centres = std::getenv("TDORT_OLD_QUAD_CENTRES") != nullptr;
        static const bool old_turned_fill = std::getenv("TDORT_OLD_TURNED_FILL") != nullptr;
        // An upright texel, or one of a cel turned a quarter (see fill_quad).
        const bool aligned = (Y[0] == Y[1] && Y[2] == Y[3] && X[0] == X[3] && X[1] == X[2]) ||
                             (!old_turned_fill && X[0] == X[1] && X[2] == X[3] && Y[0] == Y[3] && Y[1] == Y[2]);
        if (!old_centres && !aligned) {
            int64_t IX[4], IY[4];
            for (int k = 0; k < 4; ++k) { IX[k] = X[k] >> 16; IY[k] = Y[k] >> 16; }
            if (IX[0] == IX[1] && IX[1] == IX[2] && IX[2] == IX[3]) continue;
            const int pm = p.bits & 1;
            Gfx::PixelState ps{p.color, uint8_t(pm), p.amv_r, p.amv_g, p.amv_b, (p.bits & 2) != 0, uint8_t((p.bits >> 2) & 3)};
            const bool nfb = needs_fb[pm];
            const RowBlend& b = rb[pm];
            const uint16_t flat = nfb ? 0 : row_blend(b, ps, 0, r.pixc, r.flags);
            const int ytop = int(std::clamp<int64_t>(min4(IY), cy0, cy1)), ybot = int(std::clamp<int64_t>(max4(IY), cy0, cy1));
            // Each edge's crossing, (IX[d]-IX[u])*(yy-IY[u])/(IY[d]-IY[u]) + IX[u]
            // rounded toward 0, stepped from row to row with additions (floor
            // quotient and remainder) instead of a division per row: the same
            // pixels, a good deal faster for a race's thousands of small quads.
            // TDORT_OLD_QUAD_DIVIDE=1: a division per row, as before.
            static const bool old_divide = std::getenv("TDORT_OLD_QUAD_DIVIDE") != nullptr;
            struct EdgeStep { int64_t y0, y1, x0, dy, q, rem, num, dq, dr, dx; };
            EdgeStep es[4];
            int ne = 0;
            for (int e = 0; e < 4; ++e) {
                const int f = (e + 1) & 3;
                const int u = IY[e] <= IY[f] ? e : f, d = u == e ? f : e;
                if (IY[u] == IY[d] || IY[d] <= ytop || IY[u] >= ybot) continue;
                EdgeStep& st = es[ne++];
                st.y0 = IY[u]; st.y1 = IY[d]; st.x0 = IX[u]; st.dy = IY[d] - IY[u]; st.dx = IX[d] - IX[u];
                const int64_t start = std::max<int64_t>(ytop, st.y0);
                st.num = st.dx * (start - st.y0);
                st.q = st.num / st.dy; st.rem = st.num % st.dy;
                if (st.rem < 0) { st.rem += st.dy; --st.q; }          // floor
                st.dq = st.dx / st.dy; st.dr = st.dx % st.dy;
                if (st.dr < 0) { st.dr += st.dy; --st.dq; }
            }
            for (int yy = ytop; yy < ybot; ++yy) {
                int64_t cross[4];
                int n = 0;
                const bool mine = T <= 1 || owner[size_t(yy)] == w;
                for (int k = 0; k < ne; ++k) {
                    EdgeStep& st = es[k];
                    if (yy < st.y0 || yy >= st.y1) continue;
                    if (mine) {
                        if (old_divide) cross[n++] = st.dx * (yy - st.y0) / st.dy + st.x0;
                        else cross[n++] = st.q + ((st.rem != 0 && st.num < 0) ? 1 : 0) + st.x0;   // toward 0
                    }
                    st.num += st.dx; st.q += st.dq; st.rem += st.dr;
                    if (st.rem >= st.dy) { st.rem -= st.dy; ++st.q; }
                }
                if (!mine) continue;
                if (n == 2) { if (cross[1] < cross[0]) std::swap(cross[0], cross[1]); }
                else std::sort(cross, cross + n);
                uint16_t* dst = hi + size_t(yy) * W;
                for (int k = 0; k + 1 < n; k += 2) {
                    const int xa = int(std::max<int64_t>(cross[k], cx0)), xb = int(std::min<int64_t>(cross[k + 1] + 1, cx1));
                    if (tx) for (int xx = xa; xx < xb; ++xx) put_tex(dst, xx, yy, ps, b);
                    else for (int xx = xa; xx < xb; ++xx) dst[xx] = nfb ? row_blend(b, ps, dst[xx], r.pixc, r.flags) : flat;
                }
            }
            continue;
        }
        // No pixel centre (n + 0.5) inside the bounding box across or down: a
        // quad smaller than a pixel that falls between centres draws nothing
        // (far walls shrink many texels into each pixel).
        if (((maxy - 0x8000) >> 16) < ((miny - 0x8000 + 0xFFFF) >> 16) || ((maxx - 0x8000) >> 16) < ((minx - 0x8000 + 0xFFFF) >> 16)) continue;
        const int pm = p.bits & 1;
        Gfx::PixelState ps{p.color, uint8_t(pm), p.amv_r, p.amv_g, p.amv_b, (p.bits & 2) != 0, uint8_t((p.bits >> 2) & 3)};
        const bool nfb = needs_fb[pm];
        const RowBlend& b = rb[pm];
        const uint16_t flat = nfb ? 0 : row_blend(b, ps, 0, r.pixc, r.flags);
        auto qb = [&](uint16_t fb) { return row_blend(b, ps, fb, r.pixc, r.flags); };
        auto row_ok = [&](int yy) { return T <= 1 || owner[size_t(yy)] == w; };
        if (aligned) {
            const int64_t xa = min4(X), xb = max4(X);
            const int64_t ya = min4(Y), yb = max4(Y);
            const int px0 = int(std::clamp<int64_t>((xa + 0x7FFF) >> 16, cx0, cx1)), px1 = int(std::clamp<int64_t>((xb + 0x7FFF) >> 16, cx0, cx1));
            const int py0 = int(std::clamp<int64_t>((ya + 0x7FFF) >> 16, cy0, cy1)), py1 = int(std::clamp<int64_t>((yb + 0x7FFF) >> 16, cy0, cy1));
            for (int yy = py0; yy < py1; ++yy) {
                if (!row_ok(yy)) continue;
                uint16_t* d = hi + size_t(yy) * W;
                if (tx) for (int xx = px0; xx < px1; ++xx) put_tex(d, xx, yy, ps, b);
                else if (nfb) for (int xx = px0; xx < px1; ++xx) d[xx] = qb(d[xx]);
                else for (int xx = px0; xx < px1; ++xx) d[xx] = flat;
            }
            continue;
        }
        const int64_t area = (X[1] - X[0]) * (Y[2] - Y[0]) - (Y[1] - Y[0]) * (X[2] - X[0]);
        const int sign = area > 0 ? 1 : -1;
        const int bx0 = int(std::clamp<int64_t>(minx >> 16, cx0, cx1)), bx1 = int(std::clamp<int64_t>((maxx >> 16) + 1, cx0, cx1));
        int64_t row_e[4], dx_e[4], dy_e[4];
        const int64_t sx0 = (int64_t(bx0) << 16) + 0x8000, cy0f = (int64_t(ymin) << 16) + 0x8000;
        for (int e = 0; e < 4; ++e) {
            const int f = (e + 1) & 3;
            const int64_t ex = X[f] - X[e], ey = Y[f] - Y[e];
            row_e[e] = (ex * (cy0f - Y[e]) - ey * (sx0 - X[e])) * sign;
            dx_e[e] = -ey * 65536 * sign;
            dy_e[e] = ex * 65536 * sign;
        }
        const int bw = bx1 - bx0;
        for (int yy = ymin; yy < ymax; ++yy) {
            if (row_ok(yy)) {
                uint16_t* d = hi + size_t(yy) * W;
                int64_t lo = 0, hi_k = bw - 1;
                if (bw <= 6) {            // narrow: test each pixel
                    int64_t e0 = row_e[0], e1 = row_e[1], e2 = row_e[2], e3 = row_e[3];
                    for (int xx = bx0; xx < bx1; ++xx) {
                        if ((e0 | e1 | e2 | e3) >= 0) { if (tx) put_tex(d, xx, yy, ps, b); else d[xx] = nfb ? qb(d[xx]) : flat; }
                        e0 += dx_e[0]; e1 += dx_e[1]; e2 += dx_e[2]; e3 += dx_e[3];
                    }
                } else {                  // wide: the run where all four edges agree
                    for (int e = 0; e < 4 && lo <= hi_k; ++e) {
                        const int64_t rr = row_e[e], dd = dx_e[e];
                        if (dd > 0) {     // rr + k*dd >= 0  <=>  k >= ceil(-rr / dd)
                            const int64_t k = rr >= 0 ? -(rr / dd) : (-rr + dd - 1) / dd;
                            lo = std::max(lo, k);
                        } else if (dd < 0) {   // k <= floor(rr / -dd)
                            const int64_t D = -dd;
                            const int64_t k = rr >= 0 ? rr / D : -((-rr + D - 1) / D);
                            hi_k = std::min(hi_k, k);
                        } else if (rr < 0) {
                            hi_k = -1;
                        }
                    }
                    if (tx) for (int64_t k = lo; k <= hi_k; ++k) put_tex(d, bx0 + int(k), yy, ps, b);
                    else if (nfb) for (int64_t k = lo; k <= hi_k; ++k) { uint16_t& v = d[bx0 + int(k)]; v = qb(v); }
                    else for (int64_t k = lo; k <= hi_k; ++k) d[bx0 + int(k)] = flat;
                }
            }
            for (int e = 0; e < 4; ++e) row_e[e] += dy_e[e];
        }
    }
}

struct Gfx::HiPool {
    struct Batch { std::vector<HiRow> rows; std::vector<HiPix> pix; uint16_t* hi; int W, H; int left; int stripe; };
    std::vector<std::thread> th;
    std::mutex m;
    std::condition_variable work_cv, done_cv;
    std::deque<std::shared_ptr<Batch>> q;
    std::vector<size_t> next;             // per worker: the next batch number it draws
    size_t base = 0;                      // number of q.front()
    bool quit = false;
    int T = 0;
    std::vector<HiRow> rows;              // cel rows not handed out yet (one shadow)
    std::vector<HiPix> pix;
    uint16_t* p_hi = nullptr; int p_W = 0, p_H = 0;

    HiPool() {
        // One worker per CPU thread but one, up to 12: a 20-core PC (i7-14700,
        // 28 threads) drew the 4x picture with 6 and had the rest idle, and with
        // 60 fps on the drawing triples. TDORT_OLD_HI_CAP=1: at most 6, as before.
        static const bool old_cap = std::getenv("TDORT_OLD_HI_CAP") != nullptr;
        int n = std::clamp(int(std::thread::hardware_concurrency()) - 1, 0, old_cap ? 6 : 12);
        if (const char* e = std::getenv("TDORT_HI_THREADS")) n = std::clamp(std::atoi(e), 0, 16);
        T = n;
        next.assign(size_t(n), 0);
        for (int w = 0; w < n; ++w) th.emplace_back([this, w] { run(w); });
    }
    ~HiPool() {
        { std::lock_guard<std::mutex> l(m); quit = true; }
        work_cv.notify_all();
        for (auto& t : th) t.join();
    }
    void run(int w) {
        for (;;) {
            std::shared_ptr<Batch> b;
            {
                std::unique_lock<std::mutex> l(m);
                work_cv.wait(l, [&] { return quit || next[size_t(w)] < base + q.size(); });
                if (quit && next[size_t(w)] >= base + q.size()) return;
                b = q[next[size_t(w)] - base];
            }
            for (const HiRow& r : b->rows) hi_raster_row(r, b->pix.data() + r.first, b->hi, b->W, b->H, w, T, b->stripe);
            {
                std::lock_guard<std::mutex> l(m);
                ++next[size_t(w)];
                --b->left;
                while (!q.empty() && q.front()->left == 0) { q.pop_front(); ++base; }
            }
            done_cv.notify_all();
        }
    }
    void target(uint16_t* hi, int W, int H) {
        if (hi != p_hi || W != p_W || H != p_H) { submit(); p_hi = hi; p_W = W; p_H = H; }
    }
    void submit() {
        if (rows.empty()) { pix.clear(); return; }
        // TDORT_HI_DUMP=file: append the batches drawn without workers (benchmarking).
        static FILE* dump = [] { const char* e = std::getenv("TDORT_HI_DUMP"); return e ? std::fopen(e, "wb") : nullptr; }();
        if (dump && T == 0) {
            const uint32_t hdr[4] = {uint32_t(p_W), uint32_t(p_H), uint32_t(rows.size()), uint32_t(pix.size())};
            std::fwrite(hdr, 4, 4, dump);
            std::fwrite(rows.data(), sizeof(HiRow), rows.size(), dump);
            std::fwrite(pix.data(), sizeof(HiPix), pix.size(), dump);
            std::fflush(dump);
        }
        if (T == 0) {                     // no workers: draw now
            for (const HiRow& r : rows) hi_raster_row(r, pix.data() + r.first, p_hi, p_W, p_H, 0, 1, 8);
            rows.clear(); pix.clear();
            return;
        }
        auto b = std::make_shared<Batch>();
        b->rows.swap(rows); b->pix.swap(pix);
        b->hi = p_hi; b->W = p_W; b->H = p_H; b->left = T;
        b->stripe = hi_stripe(b->rows.data(), b->rows.size(), b->rows.empty() ? 1 : b->rows[0].scale);
        rows.reserve(1024); pix.reserve(65536);
        { std::lock_guard<std::mutex> l(m); q.push_back(std::move(b)); }
        work_cv.notify_all();
    }
    void wait() {
        submit();
        if (T == 0) return;
        std::unique_lock<std::mutex> l(m);
        done_cv.wait(l, [&] { return q.empty(); });
    }
    void discard() { wait(); rows.clear(); pix.clear(); p_hi = nullptr; }
};

// The cels of one picture of one screen, logged as they were drawn into its
// shadow: each row as the workers draw it, which source row it came from, and
// per cel a key (artwork, palette, format) and its four outer corners.
Gfx::Gfx(Memory& mem) : mem_(mem), frame_(kWidth * kHeight, 0), pool_(std::make_unique<HiPool>()) {}
Gfx::~Gfx() = default;

void Gfx::hi_wait() {
    static const bool stats = std::getenv("TDORT_HI_STATS") != nullptr;
    if (!stats) { pool_->wait(); return; }
    static uint64_t n = 0; static double total = 0;
    const auto t0 = std::chrono::steady_clock::now();
    pool_->wait();
    total += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    if (++n % 200 == 0) std::fprintf(stderr, "hi_wait: %llu waits, %.0f ms waiting\n", (unsigned long long)n, total);
}

void Gfx::drop_shadows() { pool_->discard(); shadows_.clear(); cur_ = -1; }

uint16_t Gfx::process_state(const PixelState& p, uint16_t fb, uint32_t pixc, uint32_t flags) {
    Pixel px{};
    px.color = p.color; px.pmode = p.pmode; px.amv_r = p.amv_r; px.amv_g = p.amv_g; px.amv_b = p.amv_b; px.msb = p.msb; px.b0 = p.b0;
    return process_with(px, fb, pixc, flags);
}


// ---- framebuffer access (LR form: line pairs share 32-bit words) -----------

uint16_t Gfx::fb_read(const CelTarget& t, int x, int y) const {
    const uint32_t base = t.read_buffer ? t.read_buffer : t.buffer;
    const int32_t w = t.read_buffer && t.read_width > 0 ? t.read_width : t.width;
    // A SetReadAddress buffer is read from the clip origin, as the console's
    // cel engine is given both addresses already moved to it (the folio moves
    // the write address; the game passes the read address moved). Alone in
    // the Dark draws the furniture in front of its characters by copying the
    // clean background (read address = background + the clip origin's offset)
    // inside a clip window around the furniture: read from the corner as well,
    // the copy came from the wrong place, wrapped round, and left a black
    // block over Carnby by the attic chair. Pebble Beach's clip origin is 0,0.
    // TDORT_OLD_READ_ORIGIN=1: read from the buffer's corner.
    static const bool old_origin = std::getenv("TDORT_OLD_READ_ORIGIN") != nullptr;
    if (t.read_buffer && !old_origin) { x -= t.clip_x; y -= t.clip_y; }
    uint32_t a = base + uint32_t(((y >> 1) * w + x) * 4 + ((y & 1) ? 2 : 0));
    return rd16(mem_, a);
}

// Debugging aid: TDORT_PIXEL_WHO=<hex address of a frame-buffer pixel> logs
// each cel write to it (the cel's flags, PLUT pointer and the value).
static uint32_t g_pixel_who = [] { const char* e = std::getenv("TDORT_PIXEL_WHO"); return e ? uint32_t(std::strtoul(e, nullptr, 16)) : 0u; }();

// TDORT_PIXEL_WHO's report, kept out of fb_write so that (called for every
// pixel) stays small enough to be inlined.
void Gfx::pixel_who(uint32_t a, uint16_t v) const {
    std::fprintf(stderr, "pixel %08X <- %04X by cel fl=%08X pre0=%08X pixc=%08X plut[0..3]=%04X %04X %04X %04X\n", a, v, r_.flags, r_.pre0,
                 r_.pixc, r_.plut[0], r_.plut[1], r_.plut[2], r_.plut[3]);
}

void Gfx::fb_write(const CelTarget& t, int x, int y, uint16_t v) {
    uint32_t a = t.buffer + uint32_t(((y >> 1) * t.width + x) * 4 + ((y & 1) ? 2 : 0));
    if (a >= kRamEnd - 1) return;   // also catches addresses that wrap past 4 GB
    if (g_pixel_who && a == g_pixel_who) pixel_who(a, v);
    mem_.ram[a] = uint8_t(v >> 8);
    mem_.ram[a + 1] = uint8_t(v);
    if (cur_ >= 0) {
        Shadow& sh = shadows_[size_t(cur_)];
        const uint32_t o = a - sh.buffer;
        if (a >= sh.buffer && o + 1 < sh.ref.size()) { sh.ref[o] = uint8_t(v >> 8); sh.ref[o + 1] = uint8_t(v); }
    } else if (dirty_ >= 0) {
        // Drawn at 1x into a buffer with a finer copy (see draw_cels): mark
        // the pixel changed even if its value is the same, so the copy takes it.
        Shadow& sh = shadows_[size_t(dirty_)];
        const uint32_t o = a - sh.buffer;
        if (a >= sh.buffer && o + 1 < sh.ref.size()) { sh.ref[o] = uint8_t(~v >> 8); sh.ref[o + 1] = uint8_t(~v); }
    }
}

// ---- pixel decoder ----------------------------------------------------------

Gfx::Pixel Gfx::decode(uint32_t raw, int bpp, bool uncoded) const {
    Pixel p{};
    const uint32_t flags = r_.flags;
    if (uncoded && bpp == 16) {
        p.color = uint16_t(raw & 0x7FFF);
        p.pmode = uint8_t((raw >> 15) & 1);
    } else if (uncoded && bpp == 8) {
        // RRRGGGBB unfolded to 5:5:5, optionally replicating high bits (REP8)
        const bool rep = r_.pre0 & kPre0Rep8;
        uint32_t r3 = (raw >> 5) & 7, g3 = (raw >> 2) & 7, b2 = raw & 3;
        uint32_t r5 = (r3 << 2) | (rep ? (r3 >> 1) : 0);
        uint32_t g5 = (g3 << 2) | (rep ? (g3 >> 1) : 0);
        uint32_t bh = b2 >> 1, bl = b2 & 1;
        uint32_t b5 = (b2 << 3) | (rep ? ((bh << 2) | (bl << 1) | bh) : 0);
        p.color = uint16_t((r5 << 10) | (g5 << 5) | b5);
    } else {
        // Coded: index the PLUT. Pixels with fewer than 5 bits take the
        // missing high index bits from the CCB's PLUTA field.
        uint32_t idx;
        bool pmode_from_plut = true;
        switch (bpp) {
        case 1: case 2: case 4: {
            uint32_t mask = (1u << bpp) - 1;
            idx = (((flags & 0xF) << 1) & 0x1E & ~mask) | (raw & mask);
            break;
        }
        case 6:
            idx = raw & 0x1F; p.pmode = uint8_t((raw >> 5) & 1); pmode_from_plut = false;
            break;
        case 8:
            idx = raw & 0x1F;
            p.amv_r = p.amv_g = p.amv_b = uint8_t(((raw >> 5) & 7) + 1);
            break;
        default:   // 16-bit coded: per-channel multipliers and P-mode in the pixel
            idx = raw & 0x1F;
            p.amv_b = uint8_t(((raw >> 5) & 7) + 1);
            p.amv_g = uint8_t(((raw >> 8) & 7) + 1);
            p.amv_r = uint8_t(((raw >> 11) & 7) + 1);
            p.pmode = uint8_t((raw >> 15) & 1); pmode_from_plut = false;
            break;
        }
        const uint16_t v = r_.plut[idx & 31];
        p.color = uint16_t(v & 0x7FFF);
        if (pmode_from_plut) p.pmode = uint8_t(v >> 15);
    }
    // The pixel's top bit as decoded (before POVER) goes to the frame buffer's
    // bit 15, which the display reads: with a VDL colour table, such pixels
    // show their RGB directly (Wing Commander III's movies mark the pixels
    // that are not in the scene's table this way).
    p.msb = p.pmode != 0;
    // P-mode override from the CCB (POVER)
    switch ((flags >> 7) & 3) {
    case 2: p.pmode = 0; break;
    case 3: p.pmode = 1; break;
    default: break;
    }
    // Only the CCB's BGND flag keeps 000 pixels opaque: the cel engine does not
    // test the preamble's BGND bit (Opera, the reference emulator, never does).
    // Return Fire sets that bit on its bushes and tree shadows, which then
    // drew their empty pixels as black boxes. TDORT_PRE0_BGND=1: honour it.
    static const bool pre0_bgnd = std::getenv("TDORT_PRE0_BGND") != nullptr;
    p.transparent = p.color == 0 && !(pre0_bgnd && (r_.pre0 & kPre0Bgnd)) && !(flags & kBgnd);
    // The CE control word (SetCEControl) of the bitmap drawn into decides the
    // blue LSB of a decoded colour and the written pixel's top and bottom bits
    // (V and H, which the display reads; bit 15 also bypasses a VDL colour
    // table). Before, every bitmap was drawn as with CECONTROL_DEFAULT: Club
    // 3DO, Creature Shock and Slam 'n Jam '95 clear B15POS (bit 15 always 0),
    // Samurai Shodown and Shock Wave set ASCALL, Shockwave 2 clears it all.
    // TDORT_OLD_CE_CONTROL=1: always the default.
    static const bool old_ce = std::getenv("TDORT_OLD_CE_CONTROL") != nullptr;
    if (!old_ce && ce_ != 0xE1500000u) {
        const bool packed = flags & kPacked;
        bool v = p.msb, h = p.color & 1;                 // the decoder's own V and H bits
        // Blue LSB: the preamble's TLLSB for unpacked cels, CE control's PDCLSB for packed.
        const uint32_t lsb_mode = packed ? (ce_ >> 20) & 3 : (r_.pre1 >> 12) & 3;
        const uint16_t c = p.color;
        const uint16_t lsb = lsb_mode == 0 ? 0 : lsb_mode == 1 ? (c & 1) : lsb_mode == 2 ? ((c >> 4) & 1) : ((c >> 5) & 1);
        p.color = uint16_t((c & ~1u) | lsb);
        // SWAPHV: H and V trade places (unless the preamble says NOSWAP).
        if ((ce_ & 0x08000000u) && (packed || !(r_.pre1 & 0x00004000u))) std::swap(v, h);
        switch (ce_ >> 30) {                              // B15POS
        case 0: p.msb = false; break;
        case 1: p.msb = true; break;
        default: p.msb = v; break;
        }
        switch ((ce_ >> 28) & 3) {                        // B0POS
        case 0: p.b0 = 2; break;
        case 1: p.b0 = 3; break;
        case 2: p.b0 = 0; break;                          // the pixel processor's bit
        default: p.b0 = uint8_t(2 | (h ? 1 : 0)); break;
        }
    } else if (!old_ce && !(flags & kPacked)) {
        // With the default control, an unpacked cel's TLLSB still applies.
        const uint32_t lsb_mode = (r_.pre1 >> 12) & 3;
        if (lsb_mode != 1) {
            const uint16_t c = p.color;
            const uint16_t lsb = lsb_mode == 0 ? 0 : lsb_mode == 2 ? ((c >> 4) & 1) : ((c >> 5) & 1);
            p.color = uint16_t((c & ~1u) | lsb);
        }
    }
    return p;
}

// ---- pixel processor (per 5-bit channel) --------------------------------------

uint16_t Gfx::process(const Pixel& p, uint16_t fb) const { return process_with(p, fb, r_.pixc, r_.flags); }

// The pixel processor's result for one 5-bit channel depends only on the
// control half-word, the PXOR flag, the cel's and the frame buffer's channel
// values and the channel's multiplier: each control value in use gets a table
// of all 9 x 32 x 32 cases, made the first time it is needed (by any thread).
// TDORT_OLD_PIXC_TABLES=1: compute every pixel as before.
static uint8_t blend_channel(uint32_t ctl, bool pxor, int32_t pc, int32_t fc, uint32_t amv) {
    const bool prim_fb = ctl & 0x8000;
    const uint32_t ms = (ctl >> 13) & 3, mf = ((ctl >> 10) & 7) + 1, sf = (ctl >> 8) & 3;
    const uint32_t div = sf == 0 ? 16 : (1u << sf);
    const uint32_t s2 = (ctl >> 6) & 3, av = (ctl >> 1) & 0x1F;
    const bool two_d = ctl & 1;
    const bool invert = av & 1, wrap = av & 4;
    const uint32_t sdv_code = (av >> 3) & 3;
    const uint32_t sdv = sdv_code == 1 ? 2 : sdv_code == 2 ? 4 : 1;
    const int32_t prim = prim_fb ? fc : pc;
    int32_t mult;
    if (ms == 0) mult = int32_t(mf);
    else if (ms == 1) mult = amv ? int32_t(amv) : int32_t(mf);
    else mult = (pc >> 2) + 1;
    // Multiplier select 2 takes the divide from the cel colour as well (its
    // channel's low 2 bits, coded as the PIXC divide), 3 from the PIXC. Real
    // Doom lights its floors and ceilings through a table of such colours
    // (2A61, 6D53, ...); divided by the PIXC's 16 for every channel they came
    // out tinted green and purple. TDORT_OLD_PIXC_MS2=1: as 3.
    static const bool old_ms2 = std::getenv("TDORT_OLD_PIXC_MS2") != nullptr;
    uint32_t dv = div;
    if (ms == 2 && !old_ms2) { const uint32_t code = uint32_t(pc) & 3; dv = code == 0 ? 16 : (1u << code); }
    const int32_t a = prim * mult / int32_t(dv);
    int32_t sec = 0;
    if (s2 == 1) sec = int32_t(av);
    else if (s2 == 2) sec = fc / int32_t(sdv);
    else if (s2 == 3) sec = pc / int32_t(sdv);
    int32_t res;
    if (pxor) res = a ^ sec;
    else if (s2 >= 2 && invert) res = a - sec;
    else res = a + sec;
    if (two_d) res >>= 1;
    res = wrap ? (res & 31) : std::clamp(res, 0, 31);
    return uint8_t(res);
}

static const uint8_t* make_blend_table(uint32_t ctl, bool pxor);
static inline const uint8_t* blend_table(uint32_t ctl, bool pxor) {
    // A cel uses one or two control values: remember the last one per thread.
    thread_local uint32_t last_key = ~0u; thread_local const uint8_t* last = nullptr;
    const uint32_t key = (ctl & 0xFFFF) | (pxor ? 0x10000u : 0u);
    if (key != last_key) { last = make_blend_table(ctl, pxor); last_key = key; }
    return last;
}
static const uint8_t* make_blend_table(uint32_t ctl, bool pxor) {
    static std::atomic<const uint8_t*> tables[2][65536];
    std::atomic<const uint8_t*>& slot = tables[pxor ? 1 : 0][ctl & 0xFFFF];
    const uint8_t* t = slot.load(std::memory_order_acquire);
    if (t) return t;
    uint8_t* n = new uint8_t[9 * 32 * 32];
    for (uint32_t m = 0; m < 9; ++m)
        for (int32_t pc = 0; pc < 32; ++pc)
            for (int32_t fc = 0; fc < 32; ++fc) n[(m * 32 + uint32_t(pc)) * 32 + uint32_t(fc)] = blend_channel(ctl, pxor, pc, fc, m);
    const uint8_t* expected = nullptr;
    if (slot.compare_exchange_strong(expected, n, std::memory_order_acq_rel)) return n;
    delete[] n;                           // another thread made it first
    return expected;
}

uint16_t Gfx::process_with(const Pixel& p, uint16_t fb, uint32_t pixc, uint32_t flags) {
    const uint32_t ctl = p.pmode ? (pixc >> 16) & 0xFFFF : pixc & 0xFFFF;
    static const bool old_tables = std::getenv("TDORT_OLD_PIXC_TABLES") != nullptr;
    uint16_t out;
    if (ctl == 0x1F40 || ctl == 0x1F00) {
        out = p.color;          // normal mode: cel colour unchanged
    } else if (!old_tables) {
        const uint8_t* t = blend_table(ctl, (flags & kPxor) != 0);
        auto ch = [&](int shift, uint8_t amv) {
            return uint32_t(t[(uint32_t(std::min<uint8_t>(amv, 8)) * 32 + ((p.color >> shift) & 31)) * 32 + ((fb >> shift) & 31)]) << shift;
        };
        out = uint16_t(ch(10, p.amv_r) | ch(5, p.amv_g) | ch(0, p.amv_b));
    } else {
        const bool prim_fb = ctl & 0x8000;
        const uint32_t ms = (ctl >> 13) & 3, mf = ((ctl >> 10) & 7) + 1, sf = (ctl >> 8) & 3;
        const uint32_t div = sf == 0 ? 16 : (1u << sf);
        const uint32_t s2 = (ctl >> 6) & 3, av = (ctl >> 1) & 0x1F;
        const bool two_d = ctl & 1;
        const bool invert = av & 1, wrap = av & 4;
        const uint32_t sdv_code = (av >> 3) & 3;
        const uint32_t sdv = sdv_code == 1 ? 2 : sdv_code == 2 ? 4 : 1;
        const uint8_t amv[3] = {p.amv_r, p.amv_g, p.amv_b};
        out = 0;
        for (int ch = 0; ch < 3; ++ch) {
            const int shift = 10 - ch * 5;
            const int32_t pc = (p.color >> shift) & 31, fc = (fb >> shift) & 31;
            const int32_t prim = prim_fb ? fc : pc;
            int32_t mult;
            if (ms == 0) mult = int32_t(mf);
            else if (ms == 1) mult = amv[ch] ? amv[ch] : int32_t(mf);
            else mult = (pc >> 2) + 1;
            static const bool old_ms2 = std::getenv("TDORT_OLD_PIXC_MS2") != nullptr;
            uint32_t dv = div;
            if (ms == 2 && !old_ms2) { const uint32_t code = uint32_t(pc) & 3; dv = code == 0 ? 16 : (1u << code); }
            const int32_t a = prim * mult / int32_t(dv);
            int32_t sec = 0;
            if (s2 == 1) sec = int32_t(av);
            else if (s2 == 2) sec = fc / int32_t(sdv);
            else if (s2 == 3) sec = pc / int32_t(sdv);
            int32_t res;
            if (flags & kPxor) res = a ^ sec;
            else if (s2 >= 2 && invert) res = a - sec;
            else res = a + sec;
            if (two_d) res >>= 1;
            res = wrap ? (res & 31) : std::clamp(res, 0, 31);
            out = uint16_t(out | (res << shift));
        }
    }
    if (out == 0 && !(flags & kNoBlk)) out = 0x0400;   // keep "black" distinct from background
    static const bool old_msb = std::getenv("TDORT_OLD_FB_MSB") != nullptr;
    if (p.msb && !old_msb) out |= 0x8000;
    if (p.b0 & 2) out = uint16_t((out & ~1u) | (p.b0 & 1));
    return out;
}

static void make_row_blend(RowBlend& b, uint32_t ctl, uint32_t flags) {
    static const bool old_tables = std::getenv("TDORT_OLD_PIXC_TABLES") != nullptr;
    static const bool old_msb = std::getenv("TDORT_OLD_FB_MSB") != nullptr;
    b = RowBlend{};
    if (old_tables) { b.slow = true; return; }
    b.direct = ctl == 0x1F40 || ctl == 0x1F00;
    if (!b.direct) b.t = blend_table(ctl, (flags & kPxor) != 0);
    b.fix_black = !(flags & kNoBlk);
    b.old_msb = old_msb;
}

// ---- projector --------------------------------------------------------------

void Gfx::plot(const CelTarget& t, int x, int y, const Pixel& px) {
    if (x < t.clip_x || y < t.clip_y || x >= t.clip_x + t.clip_w || y >= t.clip_y + t.clip_h) return;
    if (x < 0 || y < 0 || x >= t.width || y >= t.height) return;
    const uint32_t ctl = px.pmode ? (r_.pixc >> 16) & 0xFFFF : r_.pixc & 0xFFFF;
    const bool needs_fb = (ctl & 0x8000) || ((ctl >> 6) & 3) == 2;
    const uint16_t fb = needs_fb ? fb_read(t, x, y) : 0;
    fb_write(t, x, y, process(px, fb));
    ++pixels_written;
}

// Corners in 16.16, order TL, TR, BR, BL. Fills pixels whose centres are inside.
// The loops are bounded by the clip window and the bitmap (what plot() would
// refuse), the edge functions are stepped rather than recomputed, and the
// pixel processor is set up once for the quad. TDORT_OLD_FILL_QUAD=1: the
// plain version, pixel by pixel through plot().
void Gfx::fill_quad(const CelTarget& t, const Pixel& px, const int32_t (&x)[4], const int32_t (&y)[4]) {
    static const bool old_box0 = std::getenv("TDORT_OLD_QUAD_BOX") != nullptr;
    // A rotated, skewed or perspective quad is drawn row by row: its corners
    // are cut to whole pixels, each pixel row from the top corner down to (not
    // including) the bottom one crosses two edges, and every pixel from the
    // left crossing to the right one is drawn, both ends included. So a texel
    // narrower than a pixel still marks the pixels it passes through, as on
    // the console. Testing pixel centres dropped them: Battle Chess's thin
    // slanted pieces and lines came out thinner than the console's, with gaps.
    // TDORT_OLD_QUAD_CENTRES=1: test pixel centres, as before.
    static const bool old_centres = std::getenv("TDORT_OLD_QUAD_CENTRES") != nullptr;
    // A texel of a cel turned a quarter (HDX and VDY zero) is an upright
    // rectangle too, its corners in the other order. The engine draws it as
    // one, pixels whose centres it covers; drawn row by row with both span
    // ends, neighbouring texels smaller than a pixel wrote every pixel twice
    // (Escape from Monster Manor's facing walls: 22,684 pixels where the Opera
    // reference draws 11,342, the same picture). TDORT_OLD_TURNED_FILL=1: as before.
    static const bool old_turned_fill = std::getenv("TDORT_OLD_TURNED_FILL") != nullptr;
    const bool upright = y[0] == y[1] && y[2] == y[3] && x[0] == x[3] && x[1] == x[2];
    const bool turned = !old_turned_fill && x[0] == x[1] && x[2] == x[3] && y[0] == y[3] && y[1] == y[2];
    const bool aligned = upright || turned;
    const bool by_rows = !old_centres && !aligned;
    if (by_rows) {
        const int32_t X0 = x[0] >> 16, Y0 = y[0] >> 16;
        if (X0 == (x[1] >> 16) && X0 == (x[2] >> 16) && X0 == (x[3] >> 16)) return;
        if (Y0 == (y[1] >> 16) && Y0 == (y[2] >> 16) && Y0 == (y[3] >> 16)) return;
    } else if (!old_box0) {
        // No pixel centre within the corners' extent (most quads: a source
        // pixel drawn smaller than a screen pixel): nothing to draw.
        const int32_t mnx = std::min(std::min(x[0], x[1]), std::min(x[2], x[3])), mxx = std::max(std::max(x[0], x[1]), std::max(x[2], x[3]));
        if (((int64_t(mnx) - 0x8000 + 0xFFFF) >> 16) > ((int64_t(mxx) - 0x8000) >> 16)) return;
        const int32_t mny = std::min(std::min(y[0], y[1]), std::min(y[2], y[3])), mxy = std::max(std::max(y[0], y[1]), std::max(y[2], y[3]));
        if (((int64_t(mny) - 0x8000 + 0xFFFF) >> 16) > ((int64_t(mxy) - 0x8000) >> 16)) return;
    }
    // Face culling: a mirrored/rotated-away pixel has the opposite winding.
    const int64_t area = int64_t(x[1] - x[0]) * (y[2] - y[0]) - int64_t(y[1] - y[0]) * (x[2] - x[0]);
    if (area == 0) return;
    if (area > 0 && !(r_.flags & kAcw)) return;
    if (area < 0 && !(r_.flags & kAccw)) return;
    static const bool old = std::getenv("TDORT_OLD_FILL_QUAD") != nullptr;
    if (old) { fill_quad_plain(t, px, x, y); return; }

    const int lx = std::max(t.clip_x, 0), ly = std::max(t.clip_y, 0);
    const int hx = std::min(t.clip_x + t.clip_w, t.width), hy = std::min(t.clip_y + t.clip_h, t.height);
    if (lx >= hx || ly >= hy) return;
    const uint32_t ctl = px.pmode ? (r_.pixc >> 16) & 0xFFFF : r_.pixc & 0xFFFF;
    const bool needs_fb = (ctl & 0x8000) || ((ctl >> 6) & 3) == 2;
    // Most quads are one source pixel scaled to under a destination pixel and
    // cover no pixel centre at all: the colour is worked out at the first
    // pixel written, not for every quad.
    uint16_t flat = 0;
    bool have_flat = false;
    // MARIA (CCB bit 12): a source pixel drawn larger than a screen pixel
    // writes only the first pixel of its area, not all of it. Alone in the
    // Dark's credits dissolve this way, letters scaled up into scattered
    // dots; filled, they swelled into brown blocks that covered the screen.
    // TDORT_OLD_MARIA=1: filled, as before.
    static const bool old_maria = std::getenv("TDORT_OLD_MARIA") != nullptr;
    const bool maria = (r_.flags & kMaria) && !old_maria;
    bool maria_done = false;
    auto put = [&](int xx, int yy) {
        if (maria) { if (maria_done) return; maria_done = true; }
        if (needs_fb) fb_write(t, xx, yy, process(px, fb_read(t, xx, yy)));
        else {
            if (!have_flat) { flat = process(px, 0); have_flat = true; }
            fb_write(t, xx, yy, flat);
        }
        ++pixels_written;
    };
    static const bool old_box = std::getenv("TDORT_OLD_QUAD_BOX") != nullptr;

    if (by_rows) {
        int32_t X[4], Y[4];
        for (int i = 0; i < 4; ++i) { X[i] = x[i] >> 16; Y[i] = y[i] >> 16; }
        const int ytop = std::max(std::min({Y[0], Y[1], Y[2], Y[3]}), ly);
        const int ybot = std::min(std::max({Y[0], Y[1], Y[2], Y[3]}), hy);
        for (int yy = ytop; yy < ybot; ++yy) {
            int32_t cross[4];
            int n = 0;
            for (int e = 0; e < 4; ++e) {
                const int f = (e + 1) & 3;
                // from the edge's upper end, so both directions round alike
                const int u = Y[e] <= Y[f] ? e : f, d = u == e ? f : e;
                if (Y[u] == Y[d] || yy < Y[u] || yy >= Y[d]) continue;
                cross[n++] = int32_t(int64_t(X[d] - X[u]) * (yy - Y[u]) / (Y[d] - Y[u]) + X[u]);
            }
            std::sort(cross, cross + n);
            for (int k = 0; k + 1 < n; k += 2) {
                const int xa = std::max(cross[k], lx), xb = std::min(cross[k + 1] + 1, hx);
                for (int xx = xa; xx < xb; ++xx) put(xx, yy);
            }
        }
        return;
    }

    // Axis-aligned fast path (the common unrotated sprite, or turned a quarter)
    if (aligned) {
        int32_t xa = std::min({x[0], x[1], x[2], x[3]}), xb = std::max({x[0], x[1], x[2], x[3]});
        int32_t ya = std::min({y[0], y[1], y[2], y[3]}), yb = std::max({y[0], y[1], y[2], y[3]});
        // pixel n is covered if its centre n+0.5 lies in [a, b)
        int px0 = int((int64_t(xa) + 0x7FFF) >> 16), px1 = int((int64_t(xb) + 0x7FFF) >> 16);
        int py0 = int((int64_t(ya) + 0x7FFF) >> 16), py1 = int((int64_t(yb) + 0x7FFF) >> 16);
        px0 = std::max(px0, lx); px1 = std::min(px1, hx); py0 = std::max(py0, ly); py1 = std::min(py1, hy);
        for (int yy = py0; yy < py1; ++yy)
            for (int xx = px0; xx < px1; ++xx) put(xx, yy);
        return;
    }
    int32_t minx = std::min({x[0], x[1], x[2], x[3]}), maxx = std::max({x[0], x[1], x[2], x[3]});
    int32_t miny = std::min({y[0], y[1], y[2], y[3]}), maxy = std::max({y[0], y[1], y[2], y[3]});
    // Only pixels whose centres (n + 0.5) lie within the corners' extent can
    // be inside; the box used to start a pixel early and end one late, and the
    // (usually one or two) pixels it adds failed the edge tests anyway.
    int bx0, bx1, by0, by1;
    if (old_box) {
        bx0 = std::max<int>(int(minx >> 16), lx); bx1 = std::min<int>(int(maxx >> 16) + 1, hx);
        by0 = std::max<int>(int(miny >> 16), ly); by1 = std::min<int>(int(maxy >> 16) + 1, hy);
    } else {
        bx0 = std::max<int>(int((int64_t(minx) - 0x8000 + 0xFFFF) >> 16), lx);
        bx1 = std::min<int>(int((int64_t(maxx) - 0x8000) >> 16) + 1, hx);
        by0 = std::max<int>(int((int64_t(miny) - 0x8000 + 0xFFFF) >> 16), ly);
        by1 = std::min<int>(int((int64_t(maxy) - 0x8000) >> 16) + 1, hy);
    }
    if (bx0 >= bx1 || by0 >= by1) return;
    const int64_t sign = area > 0 ? 1 : -1;
    if (!old_box && bx1 - bx0 == 1 && by1 - by0 == 1) {      // one candidate pixel: test it directly
        const int64_t cx = (int64_t(bx0) << 16) + 0x8000, cy = (int64_t(by0) << 16) + 0x8000;
        for (int e = 0; e < 4; ++e) {
            const int f = (e + 1) & 3;
            const int64_t ex = int64_t(x[f]) - x[e], ey = int64_t(y[f]) - y[e];
            if ((ex * (cy - y[e]) - ey * (cx - x[e])) * sign < 0) return;
        }
        put(bx0, by0);
        return;
    }
    // e(x, y) = ex * (cy - y[e]) - ey * (cx - x[e]), times the winding's sign.
    int64_t row_e[4], dx_e[4], dy_e[4];
    const int64_t cx0 = (int64_t(bx0) << 16) + 0x8000, cy0 = (int64_t(by0) << 16) + 0x8000;
    for (int e = 0; e < 4; ++e) {
        const int f = (e + 1) & 3;
        const int64_t ex = int64_t(x[f]) - x[e], ey = int64_t(y[f]) - y[e];
        row_e[e] = (ex * (cy0 - y[e]) - ey * (cx0 - x[e])) * sign;
        dx_e[e] = -ey * 65536 * sign;
        dy_e[e] = ex * 65536 * sign;
    }
    for (int yy = by0; yy < by1; ++yy) {
        int64_t e0 = row_e[0], e1 = row_e[1], e2 = row_e[2], e3 = row_e[3];
        for (int xx = bx0; xx < bx1; ++xx) {
            if ((e0 | e1 | e2 | e3) >= 0) put(xx, yy);
            e0 += dx_e[0]; e1 += dx_e[1]; e2 += dx_e[2]; e3 += dx_e[3];
        }
        for (int e = 0; e < 4; ++e) row_e[e] += dy_e[e];
    }
}

void Gfx::fill_quad_plain(const CelTarget& t, const Pixel& px, const int32_t (&x)[4], const int32_t (&y)[4]) {
    const int64_t area = int64_t(x[1] - x[0]) * (y[2] - y[0]) - int64_t(y[1] - y[0]) * (x[2] - x[0]);
    // Axis-aligned fast path (the common unrotated sprite)
    if (y[0] == y[1] && y[2] == y[3] && x[0] == x[3] && x[1] == x[2]) {
        int32_t xa = std::min(x[0], x[1]), xb = std::max(x[0], x[1]);
        int32_t ya = std::min(y[0], y[3]), yb = std::max(y[0], y[3]);
        int px0 = int((int64_t(xa) + 0x7FFF) >> 16), px1 = int((int64_t(xb) + 0x7FFF) >> 16);
        int py0 = int((int64_t(ya) + 0x7FFF) >> 16), py1 = int((int64_t(yb) + 0x7FFF) >> 16);
        for (int yy = py0; yy < py1; ++yy)
            for (int xx = px0; xx < px1; ++xx) plot(t, xx, yy, px);
        return;
    }
    int32_t minx = std::min({x[0], x[1], x[2], x[3]}), maxx = std::max({x[0], x[1], x[2], x[3]});
    int32_t miny = std::min({y[0], y[1], y[2], y[3]}), maxy = std::max({y[0], y[1], y[2], y[3]});
    int bx0 = std::max<int>(int(minx >> 16), t.clip_x), bx1 = std::min<int>(int(maxx >> 16) + 1, t.clip_x + t.clip_w);
    int by0 = std::max<int>(int(miny >> 16), t.clip_y), by1 = std::min<int>(int(maxy >> 16) + 1, t.clip_y + t.clip_h);
    const int sign = area > 0 ? 1 : -1;
    for (int yy = by0; yy < by1; ++yy) {
        const int64_t cy = (int64_t(yy) << 16) + 0x8000;
        for (int xx = bx0; xx < bx1; ++xx) {
            const int64_t cx = (int64_t(xx) << 16) + 0x8000;
            bool inside = true;
            for (int e = 0; e < 4 && inside; ++e) {
                const int f = (e + 1) & 3;
                const int64_t ex = int64_t(x[f]) - x[e], ey = int64_t(y[f]) - y[e];
                const int64_t cross = ex * (cy - y[e]) - ey * (cx - x[e]);
                if (cross * sign < 0) inside = false;
            }
            if (inside) plot(t, xx, yy, px);
        }
    }
}

void Gfx::draw_one(const CelTarget& t, uint32_t src) {
    // The cel engine fetches source data a 32-bit word at a time and ignores
    // the low two bits of the address. The Lost Files of Sherlock Holmes
    // draws its movies as small packed tiles whose pointers are often only
    // 2-byte aligned; read from the exact byte, every row was shifted and the
    // pictures turned to streaks. TDORT_OLD_CEL_SRC_ALIGN=1: use the exact address.
    static const bool old_align = std::getenv("TDORT_OLD_CEL_SRC_ALIGN") != nullptr;
    if (!old_align) src &= ~3u;
    const uint32_t flags = r_.flags;
    const bool packed = flags & kPacked;
    if (!(flags & kCcbPre)) {           // preamble lives at the start of the source data
        r_.pre0 = rd32(mem_, src); src += 4;
        if (!packed) { r_.pre1 = rd32(mem_, src); src += 4; }
    }
    static const int kBpp[8] = {0, 1, 2, 4, 6, 8, 16, 0};
    const int bpp = kBpp[r_.pre0 & 7];
    if (!bpp) return;
    const bool uncoded = (r_.pre0 & kPre0Uncoded) && bpp >= 8;
    int rows = int((r_.pre0 >> 6) & 0x3FF) + 1;
    const int skipx = int((r_.pre0 >> 24) & 0xF);
    const bool lrform = !packed && bpp == 16 && (r_.pre1 & kPre1LrForm);
    if (lrform) rows *= 2;             // VCNT counts row pairs for LR-form source
    const int width = int(r_.pre1 & 0x7FF) + 1;
    const uint32_t stride = 4 * (bpp >= 8 ? ((r_.pre1 >> 16) & 0x3FF) + 2 : ((r_.pre1 >> 24) & 0xFF) + 2);

    // Corner engine state, kept in 12.20 fixed point
    int64_t ox = int64_t(r_.xpos) << 4, oy = int64_t(r_.ypos) << 4;
    int64_t hx = r_.hdx, hy = r_.hdy;
    const int64_t vx = int64_t(r_.vdx) << 4, vy = int64_t(r_.vdy) << 4;

    // A pixel's decoding depends only on the cel (flags, preamble, PLUT): with
    // 8 bits or fewer each value is decoded once per cel, and 16-bit pixels
    // reuse the last value (runs of one colour). TDORT_OLD_CEL_DECODE=1: decode
    // every pixel.
    static const bool old_decode = std::getenv("TDORT_OLD_CEL_DECODE") != nullptr;
    const bool small_px = bpp <= 8 && !old_decode;
    Pixel dtab[256];
    uint8_t dval[256];
    if (small_px) std::memset(dval, 0, sizeof dval);
    uint32_t last_raw = ~0u;
    Pixel last_px{};
    auto dec = [&](uint32_t raw) -> Pixel {
        if (small_px) {
            raw &= 0xFF;
            if (!dval[raw]) { dtab[raw] = decode(raw, bpp, uncoded); dval[raw] = 1; }
            return dtab[raw];
        }
        if (old_decode) return decode(raw, bpp, uncoded);
        if (raw != last_raw) { last_px = decode(raw, bpp, uncoded); last_raw = raw; }
        return last_px;
    };

    // A cel that is rotated, skewed or in perspective goes through the engine's
    // per-texel path; a rectangle (scaled or not) is drawn span by span. A
    // rectangle turned a quarter (HDX and VDY zero, no perspective) is still a
    // rectangle: the Opera reference draws it span by span and charges its
    // pixels, not its texels. Counted as texels, the two walls that face
    // Escape from Monster Manor's player cost 100,000 texels more a picture
    // than on the console, and its 3D drew 90 pictures where the console
    // draws 108. TDORT_OLD_TURNED_RECT=1: quarter-turned rectangles count texels.
    static const bool old_turned = std::getenv("TDORT_OLD_TURNED_RECT") != nullptr;
    const bool turned_rect = !old_turned && r_.hddx == 0 && r_.hddy == 0 && r_.hdx == 0 && r_.vdy == 0;
    const bool mapped = !turned_rect && (r_.hdy != 0 || r_.vdx != 0 || r_.hddx != 0 || r_.hddy != 0);

    // HD texture pack (hd_textures.h, tdort/cel_image.h): the picture's name
    // from its data and format; a replacement drawn with the colours it was
    // made from is used as it is, one drawn with them darker or tinted is
    // shaded to match (hd_k), and one drawn in other colours altogether is
    // another picture (its name with its colours). In dump mode each new
    // picture is saved as the console shows it.
    const HdTex* hd_tex = nullptr;
    // Video cels (see VidCel): a cheap fingerprint of the cel's data (128 words spread
    // over it) at its address; four changes in a row, each within 30 frames of the last,
    // and it's video until it stays the same for 30 frames.
    bool video = false;
    int vid_w = 0, vid_h = 0;             // a video cel's own size in pixels (its picture's texels map onto it)
    static const bool old_video = std::getenv("TDORT_OLD_VIDEO_CELS") != nullptr;
    if (!old_video && cur_ >= 0 && scale_ >= 2 && src < kRamEnd && rows >= 32) {
        const cel::Format vf = cel::format(flags, r_.pre0, r_.pre1);
        if (vf.bpp) {       // any layout: Killing Time's actors are 96x216 16-bit LRFORM cels
            const cel::Extent ve = cel::extent(vf, &mem_.ram[src], kRamEnd - src);
            if (ve.ok && ve.w >= 32 && ve.bytes >= 64) {
                uint64_t h = 1469598103934665603ull;
                const size_t words = ve.bytes / 4;
                for (size_t i = 0; i < 128; ++i) {
                    uint32_t w;
                    std::memcpy(&w, &mem_.ram[src + (i * words / 128) * 4], 4);
                    h = (h ^ w) * 1099511628211ull;
                }
                if (vid_.size() > 4096) { hi_wait(); vid_.clear(); }   // queued rows may use their pictures
                VidCel& vc = vid_[src];
                if (vc.hash != h) {
                    vc.streak = (vc.hash && frame_no_ - vc.changed <= 30) ? vc.streak + 1 : 1;
                    vc.hash = h; vc.changed = frame_no_;
                }
                video = vc.streak >= 4 && frame_no_ - vc.changed <= 30;
                // A game that loads its walls into one place by turns (Slayer's dungeon,
                // PO'ed) looks like video by that rule, and those walls were left blocky
                // for half a second at a time: a picture the pack has, whole or in part,
                // isn't video. TDORT_OLD_VIDEO_PACKED=1: as before.
                static const bool old_vpacked = std::getenv("TDORT_OLD_VIDEO_PACKED") != nullptr;
                if (video && !old_vpacked && hd_ && hd_->enabled && hd_->has_pack()) {
                    uint64_t parent = 0; int first = 0;
                    if (hd_->find(cel::base_key(vf, &mem_.ram[src], ve)) ||
                        (!vf.lrform && hd_->has_rows(true) &&
                         hd_->find_rows(cel::row_keys(vf, &mem_.ram[src], ve), true, parent, first)))
                        video = false;
                }
                if (video) {
                    if (!vc.counted) { vc.counted = true; ++video_addrs; }
                    ++video_cels;
                    vid_w = ve.w; vid_h = rows;
                    // Upscaled video (hd_textures.h): collecting saves each frame to
                    // textures\video\dump; a frame with an upscaled version in
                    // textures\video is drawn from it. TDORT_OLD_VIDEO_PACK=1: neither.
                    static const bool old_vpack = std::getenv("TDORT_OLD_VIDEO_PACK") != nullptr;
                    if (hd_ && !old_vpack) {
                        const uint64_t vkey = cel::base_key(vf, &mem_.ram[src], ve);
                        if (hd_->want_video_dump(vkey)) {
                            std::vector<uint32_t> img;
                            cel::decode(vf, &mem_.ram[src], kRamEnd - src, ve, r_.plut, img);
                            hd_->video_dump(vkey, img, ve.w, rows);
                        }
                        if (hd_->has_video_pack()) {
                            if (std::shared_ptr<const HdTex> t = hd_->find_video(vkey)) {
                                hi_wait();             // rows still queued may use the last frame's
                                vc.pack_tex = std::move(t);
                                hd_tex = vc.pack_tex.get();
                                ++hd_->video_hd;
                                goto video_done;
                            }
                            ++hd_->video_plain;
                        }
                    }
                    // Drawn in blocks as before: smoothed (bilinear) it looked blurred
                    // (Killing Time's actors). TDORT_VIDEO_SMOOTH=1: its own picture,
                    // smoothly sampled. Rows still queued from the last frame may read
                    // the old one: they land first.
                    static const bool vid_smooth = std::getenv("TDORT_VIDEO_SMOOTH") != nullptr;
                    if (!vid_smooth || !smooth_on) goto video_done;
                    if (!vc.tex) vc.tex = std::make_shared<HdTex>();
                    hi_wait();
                    HdTex& vt = *vc.tex;
                    cel::decode(vf, &mem_.ram[src], kRamEnd - src, ve, r_.plut, vt.argb);
                    vt.w = ve.w; vt.h = rows; vt.smooth = smooth_on; vt.opaque = true;
                    vt.c555.resize(vt.argb.size());
                    for (size_t i = 0; i < vt.argb.size(); ++i) {
                        const uint32_t c = vt.argb[i];
                        if ((c >> 24) < 128) { vt.opaque = false; vt.c555[i] = 0xFFFF; continue; }
                        vt.c555[i] = uint16_t((((c >> 19) & 31) << 10) | (((c >> 11) & 31) << 5) | ((c >> 3) & 31));
                    }
                    hd_tex = &vt;
                }
            }
        }
    }
video_done:
    uint64_t hd_key = 0;
    int hd_w = 1;
    bool hd_dump = false;
    uint16_t hd_k[3] = {256, 256, 256};
    uint16_t hd_cols[32];
    int hd_ncols = 0;
    int hd_row0 = 0, hd_tw = 1, hd_th = 1;     // the replacement: this cel's first row in it, and its size in pixels
    // A video cel's picture (its own, or an upscaled one) spans the cel: the row
    // mapping wants the cel's size, not the picture's (an upscaled frame is 4x it).
    if (hd_tex) { hd_tw = vid_w ? vid_w : hd_tex->w; hd_th = vid_h ? vid_h : hd_tex->h; }
    std::vector<uint32_t> hd_img;
    if (!video && hd_ && src < kRamEnd && (hd_->dumping() || (cur_ >= 0 && hd_->has_pack() && hd_->enabled))) {
        const cel::Format cf = cel::format(flags, r_.pre0, r_.pre1);
        const cel::Extent ce = cel::extent(cf, &mem_.ram[src], kRamEnd - src);
        if (ce.ok) {
            hd_w = ce.w;
            const uint64_t base = cel::base_key(cf, &mem_.ram[src], ce);
            hd_ncols = cel::palette(cf, r_.plut, hd_cols);
            const uint64_t full = hd_ncols ? cel::full_key(base, hd_cols, hd_ncols) : base;
            hd_key = base;
            hd_tw = hd_w; hd_th = rows;
            std::vector<uint64_t> row_keys;          // worked out only when needed
            auto rows_of = [&]() -> const std::vector<uint64_t>& {
                if (row_keys.empty() && !cf.lrform && rows >= 2) row_keys = cel::row_keys(cf, &mem_.ram[src], ce);
                return row_keys;
            };
            if (cur_ >= 0) {
                if (hd_ncols && (hd_tex = hd_->find(full))) {}                  // this very version has its own
                else if ((hd_tex = hd_->find(base)) && hd_ncols && hd_tex->ref.size() == size_t(hd_ncols) &&
                         !cel::palette_scale(hd_tex->ref.data(), hd_cols, hd_ncols, hd_k))
                    hd_tex = nullptr;                                            // other colours: not this replacement
                // Some rows of a bigger picture (a wall partly hidden): its replacement, from that row on.
                uint64_t parent = 0; int first = 0;
                if (!hd_tex && hd_->has_rows(true) && hd_->find_rows(rows_of(), true, parent, first)) {
                    const HdTex* t = hd_->find(parent);
                    if (t && t->src_w > 0 && t->src_h > 0 &&
                        (!hd_ncols || t->ref.size() != size_t(hd_ncols) || cel::palette_scale(t->ref.data(), hd_cols, hd_ncols, hd_k))) {
                        hd_tex = t; hd_row0 = first; hd_tw = t->src_w; hd_th = t->src_h;
                    }
                }
            }
            if (cur_ >= 0 && hd_->has_pack()) ++(hd_tex ? hd_->drawn_hd : hd_->drawn_plain);
            if (cur_ >= 0 && hd_->has_pack() && hd_->enabled && !hd_tex) hd_->note_missing(hd_key, hd_w, rows);
            if (hd_->dumping()) {
                uint64_t parent = 0; int first = 0;
                const bool part = hd_->has_rows(false) && hd_->find_rows(rows_of(), false, parent, first) && parent != base;
                if (part) {}                         // rows of a picture already dumped: nothing new
                else if (hd_->want_dump(base)) {
                    hd_dump = true; hd_key = base; if (!rows_of().empty()) hd_->dump_rows(base, rows_of(), hd_w, rows); }
                else if (hd_ncols) {      // seen before: in other colours altogether, it is another picture
                    uint16_t k[3];
                    const std::vector<uint16_t>* ref = hd_->dumped_colours(base);
                    if (ref && ref->size() == size_t(hd_ncols) && !cel::palette_scale(ref->data(), hd_cols, hd_ncols, k) &&
                        hd_->want_dump(full)) { hd_dump = true; hd_key = full; }
                }
                if (hd_dump) hd_img.assign(size_t(hd_w) * size_t(rows), 0u);
            }
        }
    }
    // A cel of two-line rows (LRFORM, a frame buffer used as a picture) whose
    // rows are at most half a pixel apart: at 1x only one line of each pair
    // lands on a pixel, and the game relies on that. Real Doom turns sprites
    // a quarter from a scratch strip of its screen this way, with the other
    // lines dark; at 2x-4x every line was drawn and its monsters had black
    // stripes. The finer copy now draws only the lines that drew something at
    // 1x, each widened to cover the line it hides. TDORT_OLD_HALF_LINES=1:
    // every line, as before.
    static const bool old_half_lines = std::getenv("TDORT_OLD_HALF_LINES") != nullptr;
    const bool half_lines = cur_ >= 0 && lrform && !old_half_lines && (vx || vy) &&
                            std::max(vx < 0 ? -vx : vx, vy < 0 ? -vy : vy) <= (int64_t(1) << 19);
    uint32_t row_addr = src;
    for (int row = 0; row < rows; ++row) {
        const int64_t nox = ox + vx, noy = oy + vy, nhx = hx + r_.hddx, nhy = hy + r_.hddy;
        const uint64_t row_written = pixels_written;
        // The shadow's copy of this row (see HiRow).
        HiRow* hrow = nullptr;
        if (cur_ >= 0) {
            HiPool& hp = *pool_;
            hp.rows.push_back(HiRow{ox, oy, hx, hy, nox, noy, nhx, nhy, t.clip_x * 65536, t.clip_y * 65536,
                                    int16_t(std::clamp(t.clip_x, -32000, 32000)), int16_t(std::clamp(t.clip_y, -32000, 32000)),
                                    int16_t(std::clamp(t.clip_w, 0, 32000)), int16_t(std::clamp(t.clip_h, 0, 32000)),
                                    r_.pixc, r_.flags, uint32_t(hp.pix.size()), 0, uint8_t(scale_)});
            hrow = &hp.rows.back();
            if (hd_tex) {
                hrow->tex = hd_tex; hrow->tex_row = uint16_t(hd_row0 + row); hrow->tex_w = uint16_t(hd_tw); hrow->tex_h = uint16_t(hd_th);
                hrow->tex_k[0] = hd_k[0]; hrow->tex_k[1] = hd_k[1]; hrow->tex_k[2] = hd_k[2];
            }
        }
        auto emit = [&](int col, uint32_t raw) {
            ++src_pixels;
            const Pixel px = dec(raw);
            if (px.transparent) return;
            if (hd_dump && col >= 0 && col < hd_w) {
                const uint32_t c = px.color, r5 = (c >> 10) & 31, g5 = (c >> 5) & 31, b5 = c & 31;
                hd_img[size_t(row) * size_t(hd_w) + size_t(col)] =
                    0xFF000000u | (((r5 << 3) | (r5 >> 2)) << 16) | (((g5 << 3) | (g5 >> 2)) << 8) | ((b5 << 3) | (b5 >> 2));
            }
            if (mapped) ++texels_mapped;
            if (hrow && col >= 0 && col < 65536) {
                pool_->pix.push_back(HiPix{uint16_t(col), px.color, uint8_t((px.pmode ? 1 : 0) | (px.msb ? 2 : 0) | (px.b0 << 2)), px.amv_r, px.amv_g, px.amv_b});
                ++hrow->count;
            }
            const int64_t c0 = col, c1 = col + 1;
            // Cel coordinates count from the bitmap's clip origin.
            const int32_t gx = t.clip_x * 65536, gy = t.clip_y * 65536;
            int32_t qx[4] = {gx + int32_t((ox + c0 * hx) >> 4), gx + int32_t((ox + c1 * hx) >> 4),
                             gx + int32_t((nox + c1 * nhx) >> 4), gx + int32_t((nox + c0 * nhx) >> 4)};
            int32_t qy[4] = {gy + int32_t((oy + c0 * hy) >> 4), gy + int32_t((oy + c1 * hy) >> 4),
                             gy + int32_t((noy + c1 * nhy) >> 4), gy + int32_t((noy + c0 * nhy) >> 4)};
            fill_quad(t, px, qx, qy);
        };
        if (packed) {
            const uint32_t hdr = rd32(mem_, row_addr);
            const uint32_t off = bpp >= 8 ? ((hdr >> 16) & 0x3FF) : (hdr >> 24);
            const uint32_t next = row_addr + (off + 2) * 4;
            uint64_t bit = uint64_t(row_addr) * 8 + (bpp >= 8 ? 16 : 8);
            const uint64_t end = uint64_t(next) * 8;
            // PRE0's skip count drops the first pixels of every row, packed or
            // not, and the rest start at the cel's position. Packed cels drew
            // them all, starting that many pixels to the right: Super Street
            // Fighter II Turbo's speed menu ("1 2 3", "Slow  Fast", skip 12)
            // sat 12 pixels right of the console's, so its blinking box was
            // beside the number instead of behind it.
            // TDORT_OLD_PACKED_SKIPX=1: packed cels ignore it.
            static const bool old_pskip = std::getenv("TDORT_OLD_PACKED_SKIPX") != nullptr;
            const int pskip = old_pskip ? 0 : skipx;
            auto put = [&](int c, uint32_t raw) { if (c >= pskip) emit(c - pskip, raw); };
            int col = 0;
            while (bit + 2 <= end && col < 2048) {
                const uint32_t type = bits_at(mem_, bit, 2); bit += 2;
                if (type == 0) break;                                   // end of line
                const int count = int(bits_at(mem_, bit, 6)) + 1; bit += 6;
                if (type == 1) {                                        // literal pixels
                    for (int i = 0; i < count; ++i, bit += uint64_t(bpp)) put(col++, bits_at(mem_, bit, bpp));
                } else if (type == 2) {                                 // transparent run
                    col += count;
                } else {                                                // one pixel repeated
                    const uint32_t raw = bits_at(mem_, bit, bpp); bit += uint64_t(bpp);
                    for (int i = 0; i < count; ++i) put(col++, raw);
                }
            }
            row_addr = next;
        } else if (lrform) {
            const uint32_t base = src + uint32_t(row >> 1) * stride;
            for (int i = skipx; i < width; ++i)
                emit(i - skipx, rd16(mem_, base + uint32_t(i) * 4 + ((row & 1) ? 2 : 0)));
        } else {
            const uint64_t bit0 = uint64_t(row_addr) * 8;
            for (int i = skipx; i < width; ++i) emit(i - skipx, bits_at(mem_, bit0 + uint64_t(i) * uint64_t(bpp), bpp));
            row_addr += stride;
        }
        if (hrow) {
            HiPool& hp = *pool_;
            if (half_lines && hrow->count) {
                if (pixels_written == row_written) { hp.pix.resize(hrow->first); hrow->count = 0; }   // hidden at 1x
                else { hrow->ox -= vx / 2; hrow->oy -= vy / 2; hrow->nox += vx / 2; hrow->noy += vy / 2; }
            }
            if (!hrow->count) hp.rows.pop_back();
            else if (hp.pix.size() >= 262144) hp.submit();
        }
        ox = nox; oy = noy; hx = nhx; hy = nhy;
    }
    if (hd_dump) hd_->dump(hd_key, hd_img, hd_w, rows, hd_cols, hd_ncols);
    // The corner engine leaves its position after the last row: the next cel
    // starts there unless its CCB loads a new one (YOXY).
    r_.xpos = int32_t(ox >> 4); r_.ypos = int32_t(oy >> 4);
}

int Gfx::draw_cels(const CelTarget& t, uint32_t ccb) {
    int drawn = 0;
    ce_ = t.ce_control;
    // Blending against another buffer (SetReadAddress) is drawn at 1x only:
    // that buffer's hi-res copy isn't kept in step, and the destination's
    // copy picks the change up from memory (sync) before it is shown.
    const bool reads_other = t.read_buffer && t.read_buffer != t.buffer;
    cur_ = scale_ > 1 && !reads_other ? shadow_for(t.buffer, t.width, t.height, true) : -1;
    // The finer copy used to take only the pixels whose value changed: where
    // a 1x pixel came out the same as before, the copy kept what it last had,
    // the previous frame's finer detail. Real Doom lights its floors and
    // ceilings this way every frame, and at 2x-4x thin lines of old pictures
    // (sprite and wall edges, a fireball) showed through them. Every pixel
    // these cels write now replaces the copy's. TDORT_OLD_READ_OTHER_SYNC=1:
    // only changed values, as before.
    static const bool old_ro_sync = std::getenv("TDORT_OLD_READ_OTHER_SYNC") != nullptr;
    dirty_ = scale_ > 1 && reads_other && !old_ro_sync ? shadow_for(t.buffer, t.width, t.height, false) : -1;
    if (dirty_ >= 0) sync(shadows_[size_t(dirty_)]);   // earlier changes first, so only this call's pixels are marked
    if (cur_ >= 0) {
        sync(shadows_[size_t(cur_)]);
        Shadow& sh = shadows_[size_t(cur_)];
        pool_->target(sh.hi.data(), sh.w * scale_, sh.h * scale_);
    }
    for (int guard = 0; ccb && ccb < kRamEnd - 23 && guard < 4096; ++guard) {
        ++cels_walked;
        // A CCB is read sequentially: optional groups are present only when
        // their load flag is set; values not loaded keep the previous ones.
        uint32_t a = ccb;
        r_.flags = rd32(mem_, a); a += 4;
        const uint32_t next_field = a;
        const uint32_t next = rd32(mem_, a); a += 4;
        const uint32_t src_field = a;
        uint32_t src = rd32(mem_, a); a += 4;
        // The PLUT pointer word is always fetched (and used only with LDPLUT);
        // the position is there only with YOXY. Without YOXY a cel starts where
        // the engine's position was left by the cel before it (see draw_one):
        // Escape from Monster Manor draws each line of text as one positioned
        // cel plus 12-byte cels (flags, next, source) for the following letters.
        const uint32_t plut_field = a;
        uint32_t plut = rd32(mem_, a); a += 4;
        if (r_.flags & kYoxy) { r_.xpos = int32_t(rd32(mem_, a)); r_.ypos = int32_t(rd32(mem_, a + 4)); a += 8; }
        if (r_.flags & kLdSize) {
            r_.hdx = int32_t(rd32(mem_, a)); r_.hdy = int32_t(rd32(mem_, a + 4));
            r_.vdx = int32_t(rd32(mem_, a + 8)); r_.vdy = int32_t(rd32(mem_, a + 12)); a += 16;
        }
        if (r_.flags & kLdPrs) { r_.hddx = int32_t(rd32(mem_, a)); r_.hddy = int32_t(rd32(mem_, a + 4)); a += 8; }
        if (r_.flags & kLdPpmp) { r_.pixc = rd32(mem_, a); a += 4; }
        if (r_.flags & kCcbPre) {
            r_.pre0 = rd32(mem_, a); a += 4;
            if (!(r_.flags & kPacked)) { r_.pre1 = rd32(mem_, a); a += 4; }
        }
        // Relative pointers count from the word after the pointer field.
        if (!(r_.flags & kSpAbs)) src = src_field + 4 + src;
        if (r_.flags & kLdPlut) {
            if (!(r_.flags & kPpAbs)) plut = plut_field + 4 + plut;
            static const int kBpp[8] = {0, 1, 2, 4, 6, 8, 16, 0};
            uint32_t pre0 = (r_.flags & kCcbPre) ? r_.pre0 : rd32(mem_, src);
            int bpp = kBpp[pre0 & 7];
            int n = (bpp >= 1 && bpp <= 4) ? (1 << bpp) : 32;
            for (int i = 0; i < n; ++i) r_.plut[i] = rd16(mem_, plut + uint32_t(i) * 2);
        }
        static const bool cel_trace = std::getenv("TDORT_CEL_TRACE") != nullptr;
        if (cel_trace)
            std::fprintf(stderr, "cel %08X fl=%08X x=%08X y=%08X hdx=%08X hdy=%08X vdx=%08X vdy=%08X hddx=%08X hddy=%08X pixc=%08X pre0=%08X pre1=%08X src=%08X\n",
                         ccb, r_.flags, uint32_t(r_.xpos), uint32_t(r_.ypos), uint32_t(r_.hdx), uint32_t(r_.hdy), uint32_t(r_.vdx), uint32_t(r_.vdy),
                         uint32_t(r_.hddx), uint32_t(r_.hddy), r_.pixc, r_.pre0, r_.pre1, src);
        if (cel_trace && (r_.flags & kLdPlut))
            std::fprintf(stderr, "    plut %08X: %04X %04X %04X %04X %04X %04X %04X %04X\n", plut, r_.plut[0], r_.plut[1], r_.plut[2],
                         r_.plut[3], r_.plut[4], r_.plut[5], r_.plut[6], r_.plut[7]);
        if (!(r_.flags & kSkip)) {
            const uint64_t before = pixels_written;
            draw_one(t, src); ++drawn;
            if (cel_trace) std::fprintf(stderr, "    wrote %llu pixels\n", (unsigned long long)(pixels_written - before));
        }
        if (r_.flags & kLast) break;
        uint32_t nxt = (r_.flags & kNpAbs) ? next : next_field + 4 + next;
        if (!next && (r_.flags & kNpAbs)) break;
        ccb = nxt;
    }
    cels_drawn += uint64_t(drawn);
    if (cur_ >= 0) pool_->submit();       // this call's quads go to the workers
    cur_ = -1;
    dirty_ = -1;
    return drawn;
}

} // namespace tdort
