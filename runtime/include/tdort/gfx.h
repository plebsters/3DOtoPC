// tdort/gfx.h - 3DO video: framebuffer scan-out and a software CEL engine.
#pragma once
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <array>
#include <vector>
#include "memory.h"

namespace tdort {

struct Cpu;

// Where a DrawCels call renders: a bitmap in guest memory (LR-form 16 bpp).
struct CelTarget {
    uint32_t buffer = 0;
    int32_t  width = 320, height = 240;
    // Where blended pixels read the "frame buffer" from (SetReadAddress); 0 =
    // the buffer being drawn into.
    uint32_t read_buffer = 0;
    int32_t  read_width = 0;
    int32_t  clip_x = 0, clip_y = 0, clip_w = 320, clip_h = 240;
    // The bitmap's cel engine control word (SetCEControl; CECONTROL_DEFAULT).
    uint32_t ce_control = 0xE1500000;
};

class HdTextures;
struct HdTex;

class Gfx {
    friend struct StateIO;   // savestate.cpp
public:
    static constexpr int kWidth = 320, kHeight = 240;
    // A PAL screen: up to 384 pixels a line and 288 lines, filling the same
    // 4:3 picture that 320x240 fills on NTSC.
    static constexpr int kPalWidth = 384, kPalHeight = 288;

    explicit Gfx(Memory& mem);
    ~Gfx();
    Gfx(const Gfx&) = delete;
    Gfx& operator=(const Gfx&) = delete;

    // lines: how many lines of the screen the display shows (its bitmap's
    // height); the lines below stay black, as on the console.
    // width: the screen's line width in pixels (its bitmap's width), the
    // distance from one line pair to the next in memory. A PAL screen
    // (384 wide, up to 288 lines) is shrunk to the 320x240 picture; a wider
    // bitmap shows its left part, as the console shows only the first 320
    // (NTSC) or 384 (PAL) pixels of each line.
    // top: black lines above the picture (a short screen is shown centred).
    // field: the lines of the whole picture (288 for a PAL game's field).
    void set_display_buffer(uint32_t addr, int lines = kHeight, int width = kWidth, int top = 0, int field = kHeight) {
        display_addr_ = addr; display_lines_ = lines; display_width_ = width; display_top_ = top; display_field_ = field;
        strips_.clear();
    }
    // Lines of the picture shown from other memory, after set_display_buffer
    // (a display list with more entries): (first line, lines, buffer) each.
    void set_display_strips(const std::vector<std::array<uint32_t, 3>>& s) { strips_ = s; }
    int display_lines() const { return display_lines_; }
    int display_width() const { return display_width_; }
    uint32_t display_buffer() const { return display_addr_; }
    // Colour table from the screen's display list (VDL): kHeight lines of
    // 32 entries, each 0x00RRGGBB, giving the 8-bit level of each 5-bit
    // value per channel. Empty: the standard linear table.
    void set_display_clut(const std::vector<uint32_t>* clut) { clut_ = clut ? *clut : std::vector<uint32_t>(); }
    // Background colour (0x00RRGGBB): what a 0 pixel shows. Black unless the
    // game sets it (SetScreenColor with entry 32); Escape from Monster Manor's
    // ceilings and floors are 0 pixels on a dark grey background.
    void set_display_background(uint32_t rgb) { bg_ = rgb & 0xFFFFFFu; }
    // The shown screen's display averaging (EnableHAvg / EnableVAvg): 1 across, 2 down.
    void set_display_avg(int a) { avg_ = a; }
    // Smoothing of pictures a game writes itself (movies), video cels and the display's
    // averaging: the pause menu's Smoothing (on unless the player turns it off).
    bool smooth_on = true;

    // Convert the guest framebuffer to XRGB8888.
    // 3DO bitmaps are 16bpp RGB555 stored in "LRform": each 32-bit word holds
    // the same column of two consecutive lines (even line in the high half).
    const uint32_t* scan_out();

    // Draw the CCB chain starting at ccb_addr. Returns the number of cels drawn.
    int draw_cels(const CelTarget& target, uint32_t ccb_addr);

    bool lrform = true;
    uint64_t cels_drawn = 0, pixels_written = 0;
    uint64_t src_pixels = 0;       // source pixels read (TDORT_CEL_STATS)
    // For the cel engine's time: CCBs walked (skipped ones too) and opaque texels of mapped
    // (rotated, skewed or perspective) cels, which the engine walks one by one.
    uint64_t cels_walked = 0, texels_mapped = 0;

    // ---- higher internal resolution ------------------------------------
    // Scale 2..4 draws every cel a second time into a hi-res copy of each
    // screen-sized bitmap (a "shadow"), so rotated, scaled and 3D cels get
    // smooth edges and full texture detail. The game's own 320x240 bitmaps
    // are drawn exactly as at scale 1: the game sees no difference. Pixels
    // the game writes itself (CPU, SPORT clears) are found by comparing the
    // bitmap with a copy of what the cel engine last left there, and are
    // copied into the shadow as blocks.
    void set_scale(int s);
    // HD texture packs (hd_textures.h): replacements drawn at scale 2..4, and dumping.
    void set_hd(HdTextures* hd) { hd_ = hd; }
    int  scale() const { return scale_; }
    // The picture to show: out_width() x out_height() (320*scale x 240*scale).
    // scan_out() must run first. At scale 1 it is the scan_out() picture.
    const uint32_t* out_frame() const { return scale_ > 1 && !hi_frame_.empty() ? hi_frame_.data() : frame_.data(); }
    int out_width() const { return scale_ > 1 && !hi_frame_.empty() ? kWidth * scale_ : kWidth; }
    int out_height() const { return scale_ > 1 && !hi_frame_.empty() ? kHeight * scale_ : kHeight; }
    // The game's side wrote guest memory [addr, addr+len) (SPORT): the
    // shadows take those pixels from the bitmap even if the value is the same.
    void note_write(uint32_t addr, uint32_t len);
    void drop_shadows();

private:
    // CEL engine registers; fields a CCB does not load keep their last value.
    struct Regs {
        uint32_t flags = 0, pixc = 0x1F001F00, pre0 = 0, pre1 = 0;
        int32_t  xpos = 0, ypos = 0, hdx = 1 << 20, hdy = 0, vdx = 0, vdy = 1 << 16, hddx = 0, hddy = 0;
        uint16_t plut[32] = {};
    } r_;
    uint32_t ce_ = 0xE1500000;           // the target bitmap's CE control (draw_cels)

    // b0: the written pixel's bit 0 (see CE control): 0 the pixel processor's, 2 a forced 0, 3 a forced 1.
    struct Pixel { uint16_t color; uint8_t pmode; uint8_t amv_r, amv_g, amv_b; bool transparent; bool msb; uint8_t b0 = 0; };
public:
    // A decoded pixel as the pixel processor needs it (for the shadow workers).
    struct PixelState { uint16_t color; uint8_t pmode, amv_r, amv_g, amv_b; bool msb; uint8_t b0 = 0; };
    static uint16_t process_state(const PixelState& p, uint16_t fb, uint32_t pixc, uint32_t flags);
private:
    static uint16_t process_with(const Pixel& p, uint16_t fb, uint32_t pixc, uint32_t flags);

    void draw_one(const CelTarget& t, uint32_t source);
    Pixel decode(uint32_t raw, int bpp, bool uncoded) const;
    uint16_t process(const Pixel& p, uint16_t fb) const;
    void fill_quad(const CelTarget& t, const Pixel& px, const int32_t (&x)[4], const int32_t (&y)[4]);
    void fill_quad_plain(const CelTarget& t, const Pixel& px, const int32_t (&x)[4], const int32_t (&y)[4]);
    void plot(const CelTarget& t, int x, int y, const Pixel& px);

    struct Shadow {
        uint32_t buffer = 0;
        int w = 0, h = 0;                 // the bitmap's size (1x)
        std::vector<uint16_t> hi;         // (w*s) x (h*s), one pixel per entry, top to bottom
        std::vector<uint8_t> ref;         // the bitmap's bytes as the cel engine last left them
        uint64_t used = 0;
    };
    int  dirty_ = -1;                     // shadow whose pixels 1x drawing marks changed (draw_cels)
    int  shadow_for(uint32_t buffer, int w, int h, bool create);
    void sync(Shadow& s);
    void scale_up(int shadow, int lines);

    uint16_t fb_read(const CelTarget& t, int x, int y) const;
    void     fb_write(const CelTarget& t, int x, int y, uint16_t v);
    void     pixel_who(uint32_t a, uint16_t v) const;

    const uint32_t* scan_out_resized();   // a screen not 320 wide or taller than 240 lines

    Memory& mem_;
    std::vector<uint32_t> frame_;
    std::vector<uint32_t> wide_;          // scan_out_resized: the screen at its own size
    int      display_lines_ = kHeight;
    int      display_top_ = 0;
    std::vector<std::array<uint32_t, 3>> strips_;
    int      display_field_ = kHeight;
    int      display_width_ = kWidth;
    uint32_t display_addr_ = 0;
    std::vector<uint32_t> clut_;
    uint32_t bg_ = 0;

    int scale_ = 1;
    // Video cels: a big cel whose picture changes at the same address frame after frame
    // (an actor in Killing Time, a movie played through a cel) is drawn at 2x-4x from
    // its own picture with smooth (bilinear) sampling instead of as blocks, and is
    // neither saved to an HD pack's dump nor listed as missing. TDORT_OLD_VIDEO_CELS=1: off.
    struct VidCel { uint64_t hash = 0, changed = 0; int streak = 0; bool counted = false; std::shared_ptr<HdTex> tex;
                    std::shared_ptr<const HdTex> pack_tex; };   // the upscaled frame being drawn
    std::unordered_map<uint32_t, VidCel> vid_;
    uint64_t frame_no_ = 0;
    // A screen with no cels (a movie decoded into it): the last picture, and until which
    // frame it counts as moving (enlarged smoothly), see scale_up.
    std::vector<uint32_t> plain_prev_;
    uint64_t plain_moving_until_ = 0;
    void smooth_xrgb(const uint32_t* in, int w, int h, int s, uint32_t* out);
public:
    uint64_t smooth_frames = 0, smooth_pixels = 0;
    int avg_ = 0;
    std::vector<uint32_t> avg_tmp_;
    std::vector<uint32_t> hi_wide_;       // a PAL screen's finer picture before it is shrunk
    static void blend_avg(const uint32_t* in, int w, int h, int avg, uint32_t* out);   // areas the game wrote enlarged smoothly (sync)
    uint64_t video_cels = 0, video_addrs = 0;        // cels drawn smoothly as video (draw_one), and their addresses
private:
    HdTextures* hd_ = nullptr;
    std::vector<Shadow> shadows_;
    int cur_ = -1;                        // shadow of the bitmap being drawn
    uint64_t use_clock_ = 0;
    std::vector<uint32_t> hi_frame_;
    std::vector<uint32_t> rgb_lut_;       // 16-bit pixel -> XRGB, without a colour table
    struct HiPool;                        // worker threads drawing the shadows (gfx.cpp)
    std::unique_ptr<HiPool> pool_;
    void hi_wait();                       // all queued shadow drawing done
};

} // namespace tdort
