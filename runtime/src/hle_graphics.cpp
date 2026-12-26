#include <cstdio>
#include <cstdlib>
// hle_graphics.cpp - Graphics folio replacement (screen groups, display,
// CEL entry points) plus the other folios games open at start-up.
#include "hle_os.h"
#include "font8x8.h"
#include "tdort/gfx.h"
#include <algorithm>
#include <initializer_list>
#include <tuple>
#include <cmath>

namespace tdort {

// A 16.16 product (a 32.32 value) back to 16.16 as the console's Operamath
// does: toward zero (see sdiv in the Operamath set-up for the measurement).
static int32_t mul_f16(int64_t p) {
    static const bool old = std::getenv("TDORT_OLD_OPERAMATH") != nullptr;
    if (old || p >= 0) return int32_t(p >> 16);
    return int32_t(-((-p) >> 16));
}

using namespace abi;

int32_t Portfolio::create_screen_group(uint32_t screen_items_out, uint32_t tags) {
    uint32_t screens = 1, bitmaps = 1, height = 240, width_arr = 0, height_arr = 0, buf_arr = 0, disp_type = 0;
    each_tag(tags, [&](uint32_t t, uint32_t a) {
        if (rt.cfg.trace) rt.log("CreateScreenGroup tag %u = %08X", t, a);
        switch (t) {
        case kCsgScreenCount: screens = a; break;
        case kCsgBitmapCount: bitmaps = a; break;
        case kCsgScreenHeight: case kCsgDisplayHeight: height = a; break;
        case kCsgBitmapWidthArray: width_arr = a; break;
        case kCsgBitmapHeightArray: height_arr = a; break;
        case kCsgBitmapBufArray: buf_arr = a; break;
        case kCsgDisplayType: disp_type = a; break;
        default: break;
        }
    });
    if (!disp_type) disp_type = rt.cfg.refresh_hz == 50 ? 2 : 1;   // the console's own: DI_TYPE_PAL1 on a PAL one
    screens = std::clamp<uint32_t>(screens, 1, 8);
    bitmaps = std::clamp<uint32_t>(bitmaps, 1, 8);
    // The OS makes one bitmap per screen whatever CSG_TAG_BITMAPCOUNT says
    // (its screen code forces the count to 1), so screen n takes entry n of
    // the buffer array. Star Control II asks for 4 bitmaps per screen and
    // passes 4 buffers: the second screen got garbage from past the end of
    // the array, and clearing it through the SPORT device wiped the game's
    // code. TDORT_OLD_CSG_BITMAPS=1: honour the count.
    static const bool old_count = std::getenv("TDORT_OLD_CSG_BITMAPS") != nullptr;
    if (!old_count) bitmaps = 1;

    // ScreenGroup: ItemNode, sg_Y, sg_ScreenHeight, sg_DisplayHeight,
    // sg_SharedList (List), sg_Add_SG_Called, sg_ScreenList (List). Games walk
    // sg_ScreenList: Snow Job hands each screen's buffer to ControlMem that
    // way, and with the list missing it looped forever at start-up.
    constexpr uint32_t kSgY = 36, kSgScreenHeight = 40, kSgDisplayHeight = 44, kSgSharedList = 48,
                       kSgScreenList = 84, kSgSize = kSgScreenList + list::Size;
    HleItem& g = new_item(ItemKind::ScreenGroup, kSubsysGraphics, kNodeScreenGroup, kSgSize, "ScreenGroup");
    const int32_t group = g.num;
    {
        const uint32_t ga = g.addr;
        w32(ga + kSgY, 0);
        w32(ga + kSgScreenHeight, height);
        w32(ga + kSgDisplayHeight, height);
        list_init(ga + kSgSharedList, 0);
        list_init(ga + kSgScreenList, 0);
    }
    for (uint32_t s = 0; s < screens; ++s) {
        HleItem& scr = new_item(ItemKind::Screen, kSubsysGraphics, kNodeScreen, screen::Size, "Screen");
        const int32_t scr_num = scr.num;
        const uint32_t scr_addr = scr.addr;
        if (disp_type == 2 || disp_type == 3) screen_pal_type_[scr_num] = true;   // DI_TYPE_PAL1, DI_TYPE_PAL2
        list_init(scr_addr + screen::BitmapList, 0);
        w32(scr_addr + screen::ScreenGroupPtr, item(group)->addr);
        w32(scr_addr + screen::BitmapCount, bitmaps);
        for (uint32_t b = 0; b < bitmaps; ++b) {
            uint32_t w = width_arr ? r32(width_arr + 4 * b) : 320;
            uint32_t h = height_arr ? r32(height_arr + 4 * b) : height;
            uint32_t buf = buf_arr ? r32(buf_arr + 4 * (s * bitmaps + b)) : 0;
            if (rt.cfg.trace) rt.log("  screen %u bitmap %u: %ux%u buffer %08X", s, b, w, h, buf);
            const bool ours = !buf;
            if (!buf) buf = alloc(w * h * 2, kMemVram);
            HleItem& bm = new_item(ItemKind::Bitmap, kSubsysGraphics, kNodeBitmap, bitmap::Size, "Bitmap");
            bm.buffer = buf;
            bm.owns_buffer = ours && buf;
            w32(bm.addr + bitmap::Buffer, buf);
            w32(bm.addr + bitmap::Width, w);
            w32(bm.addr + bitmap::Height, h);
            w32(bm.addr + bitmap::ClipWidth, w);
            w32(bm.addr + bitmap::ClipHeight, h);
            if (!old_gfx_rules()) w32(bm.addr + bitmap::CEControl, kCeControlDefault);
            list_add_tail(scr_addr + screen::BitmapList, bm.addr);
            if (b == 0) w32(scr_addr + screen::TempBitmap, bm.addr);
            item(scr_num)->children.push_back(bm.num);
        }
        // Each screen gets its VDL item, as on the console, in scr_VDLPtr and
        // scr_VDLItem; SetVDL hands the same item back as the screen's
        // default. Waialae Country Club deletes each screen's VDL item itself
        // when it leaves a scene; with the fields 0 those deletes failed.
        // TDORT_OLD_SCREEN_VDL=1: no VDL item until SetVDL asks for one.
        static const bool old_vdl = std::getenv("TDORT_OLD_SCREEN_VDL") != nullptr;
        if (!old_vdl) {
            HleItem& v = new_item(ItemKind::Generic, kSubsysGraphics, 6, 16, "VDL");
            const int32_t vdl_num = v.num;
            const uint32_t vdl_addr = v.addr;
            screen_default_vdl_[scr_num] = vdl_num;
            w32(scr_addr + screen::VdlPtr, vdl_addr);
            w32(scr_addr + screen::VdlItem, uint32_t(vdl_num));
            item(scr_num)->children.push_back(vdl_num);
        }
        item(group)->children.push_back(scr_num);
        list_add_tail(item(group)->addr + kSgScreenList, scr_addr);
        if (screen_items_out) w32(screen_items_out + 4 * s, uint32_t(scr_num));
    }
    rt.log("CreateScreenGroup: %u screen(s) x %u bitmap(s) -> group %d", screens, bitmaps, group);
    return group;
}

// The frame buffer address of pixel (x, y) in a screen or bitmap item.
// 3DO bitmaps are LR-form: each 32-bit word holds one column of two lines,
// the even line in the high half. Returns 0 for a bad item or position.
uint32_t Portfolio::pixel_address(int32_t item_num, int32_t x, int32_t y) {
    HleItem* it = item(item_num);
    if (it && it->kind == ItemKind::Screen && !it->children.empty()) it = item(it->children[0]);
    if (!it || it->kind != ItemKind::Bitmap) return 0;
    const int32_t w = int32_t(r32(it->addr + bitmap::Width)), h = int32_t(r32(it->addr + bitmap::Height));
    // As the folio does: x and y count from the bitmap's corner and must lie
    // within the clip window's width and height (its origin is not added).
    // TDORT_OLD_GFX_RULES=1: the whole bitmap.
    int32_t lw = w, lh = h;
    if (!old_gfx_rules()) {
        const int32_t cw = int32_t(r32(it->addr + bitmap::ClipWidth)), ch = int32_t(r32(it->addr + bitmap::ClipHeight));
        if (cw > 0) lw = std::min(cw, w);
        if (ch > 0) lh = std::min(ch, h);
    }
    if (x < 0 || y < 0 || x >= lw || y >= lh) return 0;
    return r32(it->addr + bitmap::Buffer) + uint32_t(((y >> 1) * w + x) * 4 + (y & 1) * 2);
}

// Colour table loaded by a VDL, line by line. Each entry is four header
// words (control with the line count, current and previous frame buffer,
// next entry) followed by colour words: bit 31 clear, bits 30-29 the channel
// (0 all, 1 blue, 2 green, 3 red), bits 28-24 the entry, then 8-bit R, G, B.
// Words with bit 31 set are display controls. Returns an empty table when
// the list only loads (close to) the standard linear ramp.
std::vector<uint32_t> Portfolio::parse_vdl_clut(uint32_t vdl, uint32_t words) {
    constexpr int kLines = Gfx::kHeight;
    uint32_t cur[32];
    for (uint32_t i = 0; i < 32; ++i) { const uint32_t l = (i << 3) | (i >> 2); cur[i] = (l << 16) | (l << 8) | l; }
    // After the 32 colours of each line: the line's background colour, what a
    // 0 pixel shows (top byte 0xE0 in the list; bit 31 here: given).
    // National/Panasonic Collection's pictures have one for each line; left
    // out, their gold backgrounds were full of black specks.
    // TDORT_OLD_VDL_BACKGROUND=1: left out.
    static const bool old_bg = std::getenv("TDORT_OLD_VDL_BACKGROUND") != nullptr;
    std::vector<uint32_t> t(size_t(kLines) * 33);
    uint32_t back = 0;
    bool custom = false;
    // Whether bit 15 of a pixel skips the colour table. On (as before) until
    // a display control word in the list says otherwise: Real Doom's list
    // turns it off, and the console shows its pixels with bit 15 set through
    // the colour table; skipping it, distant walls showed bright speckles.
    // TDORT_OLD_VDL_BYPASS=1: bit 15 always skips the table.
    static const bool old_bypass = std::getenv("TDORT_OLD_VDL_BYPASS") != nullptr;
    bool bypass = true;
    int line = 0;
    uint32_t e = vdl;
    const uint32_t end = vdl + std::max<uint32_t>(words, 4) * 4;
    for (int guard = 0; guard < 512 && line < kLines && e && guest_range_ok(e, 16); ++guard) {
        const uint32_t ctl = r32(e), next = r32(e + 12);
        int count = int(ctl & 0x1FF);
        // Colour words run up to the next entry (relative: counted from the
        // word after the header) or for the length field's words.
        uint32_t next_addr = (ctl & 0x40000) ? e + 16 + next : next;
        uint32_t stop = (next_addr > e + 16 && next_addr - e <= 0x400) ? next_addr : e + 16 + ((ctl >> 9) & 0x3F) * 4;
        bool colors_only = false;
        for (uint32_t a = e + 16; a < stop && guest_range_ok(a, 4); a += 4) {
            const uint32_t w = r32(a);
            // Display control (top bits 110): bit 25 lets a pixel with bit 15
            // set skip the colour table; bit 1 makes the entry's later
            // display controls be ignored.
            if ((w & 0xE0000000u) == 0xC0000000u && !old_bypass) {
                if (!colors_only) { bypass = (w >> 25) & 1; colors_only = (w >> 1) & 1; }
                continue;
            }
            if ((w >> 24) == 0xE0 && !old_bg) { back = 0x80000000u | (w & 0xFFFFFFu); if (w & 0xFFFFFFu) custom = true; }
            if (w & 0x80000000u) continue;
            const uint32_t pen = (w >> 24) & 31, sel = (w >> 29) & 3;
            const uint32_t mask = sel == 0 ? 0xFFFFFFu : sel == 1 ? 0xFFu : sel == 2 ? 0xFF00u : 0xFF0000u;
            cur[pen] = (cur[pen] & ~mask) | (w & mask);
        }
        for (uint32_t i = 0; i < 32 && !custom; ++i) {
            const int lin = int((i << 3) | (i >> 2));
            for (int sh = 0; sh < 24; sh += 8)
                if (std::abs(int((cur[i] >> sh) & 0xFF) - lin) > 12) { custom = true; break; }
        }
        if (!bypass) custom = true;
        if (count == 0) count = 1;
        for (int k = 0; k < count && line < kLines; ++k, ++line) {
            std::copy(cur, cur + 32, &t[size_t(line) * 32]);
            t[size_t(kLines) * 32 + size_t(line)] = back;
            if (!bypass) t[size_t(line) * 32] |= 0x80000000u;   // Gfx: no bypass on this line
        }
        if (next_addr == 0 || next_addr == e || (words && next_addr >= end + 0x400)) break;
        e = next_addr;
    }
    for (; line < kLines; ++line) {
        std::copy(cur, cur + 32, &t[size_t(line) * 32]);
        t[size_t(kLines) * 32 + size_t(line)] = back;
        if (!bypass) t[size_t(line) * 32] |= 0x80000000u;
    }
    if (!custom) return {};
    if (rt.cfg.trace) rt.log("VDL %08X: custom colour table", vdl);
    return t;
}

// The colour table the shown screen uses: one its own display list loads
// (SetVDL), else one set with SetScreenColor(s), else the standard ramp.
void Portfolio::apply_display_clut() {
    const std::vector<uint32_t>* clut = nullptr;
    if (auto sv = screen_vdl_.find(shown_screen_); sv != screen_vdl_.end())
        if (auto t = vdl_clut_.find(sv->second); t != vdl_clut_.end()) clut = &t->second;
    if (!clut)
        if (auto t = screen_clut_.find(shown_screen_); t != screen_clut_.end()) clut = &t->second;
    rt.gfx->set_display_clut(clut);
    auto bg = screen_bg_.find(shown_screen_);
    rt.gfx->set_display_background(bg != screen_bg_.end() ? bg->second : 0);
    auto av = screen_avg_.find(shown_screen_);
    rt.gfx->set_display_avg(av != screen_avg_.end() ? av->second : 0);
}

// SetScreenColors(screen, entries, count): each entry is the palette index in
// the top byte (0-31; 0xE0 or 32 is the background colour) and 8-bit R, G, B,
// and replaces that colour on every line of the screen, at once if it is on
// show; entry 32 is the colour of 0 pixels. Killing Time fades between scenes this way, in steps of 32 colours,
// then puts the standard colours back with ResetScreenColors; with the calls
// ignored the pictures cut straight to the next one.
int32_t Portfolio::set_screen_colors(int32_t screen, const std::vector<uint32_t>& entries) {
    HleItem* scr = item(screen);
    if (!scr || scr->kind != ItemKind::Screen) return kErrGrafBadItem;
    if (!old_gfx_rules() && !may_use(*scr)) { refused("SetScreenColors", "screen not owned or opened"); return kErrGrafNotOwner; }
    auto pal = screen_pal_.find(screen);
    int32_t err = 0;
    if (pal == screen_pal_.end()) {
        std::array<uint32_t, 32> lin{};
        for (uint32_t i = 0; i < 32; ++i) { const uint32_t l = (i * 255) / 31; lin[i] = (l << 16) | (l << 8) | l; }
        pal = screen_pal_.emplace(screen, lin).first;
    }
    for (const uint32_t e : entries) {
        uint32_t idx = e >> 24;
        if (idx == 0xE0) idx = 32;
        if (idx > 32) { err = kErrGrafIndexRange; break; }   // as on the console, the earlier entries stay set
        if (idx < 32) pal->second[idx] = e & 0xFFFFFFu;
        else screen_bg_[screen] = e & 0xFFFFFFu;         // 32: the background colour (0 pixels)
    }
    bool linear = true;
    for (uint32_t i = 0; i < 32 && linear; ++i) {
        const int lin = int((i * 255) / 31);
        for (int sh = 0; sh < 24; sh += 8)
            if (std::abs(int((pal->second[i] >> sh) & 0xFF) - lin) > 2) { linear = false; break; }
    }
    if (linear) screen_clut_.erase(screen);
    else {
        std::vector<uint32_t>& t = screen_clut_[screen];
        t.resize(size_t(Gfx::kHeight) * 32);
        // A screen's own display list does not let pixels with bit 15 skip
        // its colours: Gex fades its title to black this way, and on the
        // console the whole picture fades; skipping the table, the half of
        // its pixels with bit 15 stayed lit (a black and pale blue title for
        // 4 s where the console is black). TDORT_OLD_SCREEN_BYPASS=1: they
        // skip it, as before.
        static const bool old_bypass = std::getenv("TDORT_OLD_SCREEN_BYPASS") != nullptr;
        for (int y = 0; y < Gfx::kHeight; ++y) {
            std::copy(pal->second.begin(), pal->second.end(), &t[size_t(y) * 32]);
            if (!old_bypass) t[size_t(y) * 32] |= 0x80000000u;   // Gfx: no bypass on this line
        }
    }
    if (screen == shown_screen_) apply_display_clut();
    return err;
}

int32_t Portfolio::display_screen(int32_t s0, int32_t s1) {
    HleItem* scr = item(s0);
    if (!scr || scr->kind != ItemKind::Screen || scr->children.empty()) return kErrGrafBadItem;
    // As the folio does: the second screen (shown on odd fields; 0 = the
    // first) must be a screen too, both must be the caller's or opened by it,
    // and both in the same screen group. The odd field shows the first screen
    // here too (interlaced pairs are logged once). TDORT_OLD_GFX_RULES=1: no
    // checks.
    if (!old_gfx_rules()) {
        HleItem* odd = s1 ? item(s1) : scr;
        if (!odd || odd->kind != ItemKind::Screen) { refused("DisplayScreen", "second screen not a screen"); return kErrGrafBadItem; }
        if (!may_use(*scr) || !may_use(*odd)) { refused("DisplayScreen", "screen not owned or opened"); return kErrGrafNotOwner; }
        if (r32(scr->addr + screen::ScreenGroupPtr) != r32(odd->addr + screen::ScreenGroupPtr)) {
            refused("DisplayScreen", "screens from different groups");
            return kErrGrafMixedScreens;
        }
        if (odd != scr && stub_counts_["interlaced"]++ == 0)
            rt.log("DisplayScreen(%d, %d): two screens, one per field (interlaced); the first is shown", s0, s1);
    }
    // A display list set with SetVDL decides which memory the screen shows.
    shown_screen_ = s0;
    apply_display_clut();
    // The display reads the screen with its bitmap's line width: a PAL disc's
    // 384-wide screens (Powers Kingdom's European disc) were read 320 pixels a
    // line pair and showed as torn stripes. 384-wide screens may have up to
    // 288 lines (PAL); see Gfx::scan_out_resized. TDORT_OLD_DISPLAY_WIDTH=1:
    // always 320 wide and at most 240 lines, as before.
    static const bool old_width = std::getenv("TDORT_OLD_DISPLAY_WIDTH") != nullptr;
    auto shape = [&](const HleItem* bm, int32_t& w, int32_t& max_lines) {
        w = bm ? int32_t(r32(bm->addr + bitmap::Width)) : Gfx::kWidth;
        if (old_width || w <= 0 || w > 1280) w = Gfx::kWidth;
        const bool pal = w == Gfx::kPalWidth || rt.cfg.refresh_hz == 50;
        max_lines = (pal && !old_width) ? Gfx::kPalHeight : Gfx::kHeight;
    };
    if (auto v = screen_vdl_buffer_.find(s0); v != screen_vdl_buffer_.end()) {
        // A display list showing a bitmap's memory: that bitmap's line width.
        // (The width bits of the VDL itself are not decoded.)
        const HleItem* match = nullptr;
        if (!old_width)
            for (const HleItem& it : items_)
                if (it.kind == ItemKind::Bitmap && it.alive && r32(it.addr + bitmap::Buffer) == v->second) { match = &it; break; }
        int32_t w = Gfx::kWidth, max_lines = Gfx::kHeight, lines = Gfx::kHeight;
        if (match) {
            shape(match, w, max_lines);
            const int32_t h = int32_t(r32(match->addr + bitmap::Height));
            if (w != Gfx::kWidth) lines = (h <= 0 || h > max_lines) ? max_lines : h;   // 320 wide: 240 lines as before
        }
        // A list whose picture starts lower down, or covers fewer lines (see SubmitVDL).
        int32_t top = 0;
        if (auto sv = screen_vdl_.find(s0); sv != screen_vdl_.end())
            if (auto band = vdl_band_.find(sv->second); band != vdl_band_.end()) {
                top = band->second.first;
                lines = std::min(band->second.second, max_lines - std::max(top, 0));
            }
        // A PAL game's list covers the PAL field too, from its first line, as
        // its other screens do (below): Virtuoso's European disc.
        static const bool old_field = std::getenv("TDORT_OLD_PAL_FIELD") != nullptr || std::getenv("TDORT_OLD_VDL_LINES") != nullptr;
        const int32_t field = rt.cfg.refresh_hz == 50 && !old_field && w == Gfx::kWidth ? int32_t(Gfx::kPalHeight) : int32_t(Gfx::kHeight);
        rt.gfx->set_display_buffer(v->second, lines, w, top, field);
        if (auto sv = screen_vdl_.find(s0); sv != screen_vdl_.end())
            if (auto m = vdl_more_.find(sv->second); m != vdl_more_.end()) rt.gfx->set_display_strips(m->second);
    } else if (HleItem* bm = item(scr->children[0])) {
        // A screen shows as many lines as its bitmap has; a 200-line screen
        // (Doom) leaves the bottom 40 lines black instead of showing the start
        // of whatever lies after it in memory (TDORT_FULL_DISPLAY=1: always 240,
        // 288 on a PAL screen).
        static const bool full = std::getenv("TDORT_FULL_DISPLAY") != nullptr;
        const int32_t h = int32_t(r32(bm->addr + bitmap::Height));
        int32_t w = Gfx::kWidth, max_lines = Gfx::kHeight;
        shape(bm, w, max_lines);
        const int32_t lines = (full || h <= 0 || h > max_lines) ? max_lines : h;
        // The OS's display list centres a short screen: Johnny Bazookatone's
        // 192-line screens show from line 24 on the console. Shown from the
        // top, every frame of its films sat 24 lines high (4% of frames
        // matched the console's). TDORT_OLD_SCREEN_TOP=1: from the top.
        static const bool old_top = std::getenv("TDORT_OLD_SCREEN_TOP") != nullptr;
        // A PAL game shows the PAL field of 288 lines, as a European console
        // does: a screen of a PAL display type (the default there) is centred
        // in it (Battle Chess's 244-line board from line 22, its 240-line
        // screens from line 24, Syndicate's too); one made as NTSC sits in the
        // top 240 lines. Shown in 240 lines, Battle Chess's board lost its
        // last 4 lines and every picture sat high. TDORT_OLD_PAL_FIELD=1: PAL
        // screens of 320 pixels are shown in 240 lines, as before.
        static const bool old_field = std::getenv("TDORT_OLD_PAL_FIELD") != nullptr;
        const bool pal_game = rt.cfg.refresh_hz == 50 && !old_field && w == Gfx::kWidth;
        const bool pal_type = screen_pal_type_.count(s0) != 0;
        const int32_t field = pal_game ? int32_t(Gfx::kPalHeight) : max_lines;   // 384 wide: up to 288 lines
        const int32_t shown = std::min(lines, (pal_game && !pal_type) ? int32_t(Gfx::kHeight) : field);
        const int32_t centre_in = (pal_game && pal_type) ? field : Gfx::kHeight;
        const int32_t top = (old_top || w != Gfx::kWidth || shown >= centre_in) ? 0 : (centre_in - shown) / 2;
        rt.gfx->set_display_buffer(r32(bm->addr + bitmap::Buffer), shown, w, top, field);
    }
    if (std::getenv("TDORT_DEBUG_DISPLAY")) {
        HleItem* bm = item(scr->children[0]);
        rt.log("DisplayScreen(%d): showing %08X (bitmap %d buffer %08X)", s0, rt.gfx->display_buffer(),
               bm ? bm->num : 0, bm ? r32(bm->addr + bitmap::Buffer) : 0);
    }
    // The console's DisplayScreen only sets the display list the next field
    // shows and returns; it does not wait. Here it used to end the frame,
    // which paced games that also wait for the frame on their own timer twice:
    // Super Street Fighter II Turbo's fights ran at half speed. With the cel
    // engine's time counted as on the console (see draw_cels), games that
    // draw more than a frame's worth now slow down by themselves, as there
    // (Escape from Monster Manor's 3D stays at the console's 14 to 28 frames
    // a second). TDORT_OLD_DISPLAY_WAIT=1: DisplayScreen ends the frame.
    static const bool old_wait = std::getenv("TDORT_OLD_DISPLAY_WAIT") != nullptr;
    if (static const bool cs = std::getenv("TDORT_CEL_STATS") != nullptr; cs) {
        // One line per DisplayScreen: drawing work since the previous one and the
        // CPU clocks used in this frame so far (timing comparisons with the console).
        static uint64_t l_cels = 0, l_walk = 0, l_px = 0, l_src = 0, l_tex = 0; static uint32_t l_frame = 0;
        Gfx& g = *rt.gfx;
        rt.log("celstats frame=%u dframes=%u cels=%llu walked=%llu dst=%llu src=%llu texels=%llu cpu=%llu", frame_no_, frame_no_ - l_frame,
               (unsigned long long)(g.cels_drawn - l_cels), (unsigned long long)(g.cels_walked - l_walk), (unsigned long long)(g.pixels_written - l_px),
               (unsigned long long)(g.src_pixels - l_src), (unsigned long long)(g.texels_mapped - l_tex),
               (unsigned long long)(c.cycles - rt.frame_start_cycles));
        l_cels = g.cels_drawn; l_walk = g.cels_walked; l_px = g.pixels_written; l_src = g.src_pixels; l_tex = g.texels_mapped; l_frame = frame_no_;
    }
    if (!old_wait) return 0;
    rt.request_vblank_wait();
    return 0;
}

// DrawCels / DrawScreenCels as the folio checks them: a bitmap (a screen)
// that is the caller's or opened by it (GRAFERR_NOTOWNER otherwise).
// TDORT_OLD_GFX_RULES=1: anyone may draw into anything.
int32_t Portfolio::draw_cels_checked(int32_t bitmap_item, uint32_t ccb) {
    if (!old_gfx_rules()) {
        const HleItem* bm = item(bitmap_item);
        if (!bm || bm->kind != ItemKind::Bitmap) return kErrGrafBadItem;
        if (!may_use(*bm)) { refused("DrawCels", "bitmap not owned or opened"); return kErrGrafNotOwner; }
    }
    return draw_cels(bitmap_item, ccb);
}

int32_t Portfolio::draw_screen_cels_checked(int32_t screen_item, uint32_t ccb) {
    HleItem* scr = item(screen_item);
    if (!old_gfx_rules()) {
        if (!scr || scr->kind != ItemKind::Screen || scr->children.empty()) return kErrGrafBadItem;
        if (!may_use(*scr)) { refused("DrawScreenCels", "screen not owned or opened"); return kErrGrafNotOwner; }
    }
    return (scr && !scr->children.empty()) ? draw_cels(scr->children[0], ccb) : kErrGrafBadItem;
}

// The folio draws FillRect (and DrawTo) with the cel engine: a one-pixel cel
// of the foreground pen, stretched over the rectangle or skewed along the
// line, drawn with DrawCels. So a rectangle goes through the clip window and
// origin and the cel timing like any cel, and one given right-to-left or
// bottom-to-top is drawn all the same. Here rectangles used to be plotted
// directly (a reversed one drew nothing). TDORT_OLD_GFX_PRIMS=1: the direct
// way. (DrawTo: see there.)
int32_t Portfolio::draw_prim_cel(int32_t bitmap_item, uint32_t pen, int32_t x, int32_t y,
                                 int32_t hdx, int32_t hdy, int32_t vdx, int32_t vdy) {
    if (!prim_ccb_) prim_ccb_ = rt.hle_alloc(17 * 4 + 3 * 4);
    const uint32_t ccb = prim_ccb_, pix = prim_ccb_ + 17 * 4;
    w32(pix + 0, (0u << 6) | 0x10 | 6);                   // PRE0: 1 line, linear, 16 bpp
    w32(pix + 4, 0);                                      // PRE1: 1 pixel wide
    w32(pix + 8, pen << 16);                              // the pen colour
    const uint32_t flags = 0x00040000 | 0x00020000 | 0x40000000 | 0x10000000 | 0x20 | 0x10 |
                           0x04000000 | 0x01000000 | 0x02000000 | 0x00200000;   // ACW ACCW LAST SPABS BGND NOBLK LDSIZE LDPPMP LDPRS YOXY
    const uint32_t f[17] = {flags, 0, pix, 0, uint32_t(x), uint32_t(y), uint32_t(hdx), uint32_t(hdy), uint32_t(vdx),
                            uint32_t(vdy), 0, 0, 0x1F401F40, 0, 0, 1, 1};
    for (int i = 0; i < 17; ++i) w32(ccb + 4 * i, f[i]);
    return draw_cels_checked(bitmap_item, ccb);
}

int32_t Portfolio::draw_cels(int32_t bitmap_item, uint32_t ccb) {
    HleItem* bm = item(bitmap_item);
    if (!bm || bm->kind != ItemKind::Bitmap) return kErrGrafBadItem;
    CelTarget t;
    if (!old_gfx_rules()) {
        const uint32_t ce = r32(bm->addr + bitmap::CEControl);
        t.ce_control = ce;
        // ASCALL, CFBDSUB and CFBDLSB are not modelled (nor in Opera); the
        // rest is (see Gfx::decode).
        if (ce != kCeControlDefault && stub_counts_["cecontrol"]++ == 0)
            rt.log("DrawCels into bitmap %d with CE control %08X (default %08X)%s", bitmap_item, ce, kCeControlDefault,
                   ((ce ^ kCeControlDefault) & 0x05C00000u) ? ": its ASCALL/CFBD bits are drawn as with the default" : "");
    }
    t.buffer = r32(bm->addr + bitmap::Buffer);
    t.width = int32_t(r32(bm->addr + bitmap::Width));
    t.height = int32_t(r32(bm->addr + bitmap::Height));
    t.clip_x = int32_t(r32(bm->addr + bitmap::ClipX));
    t.clip_y = int32_t(r32(bm->addr + bitmap::ClipY));
    t.clip_w = int32_t(r32(bm->addr + bitmap::ClipWidth));
    t.clip_h = int32_t(r32(bm->addr + bitmap::ClipHeight));
    if (t.width <= 0 || t.width > 1280) t.width = 320;
    if (t.height <= 0 || t.height > 960) t.height = 240;
    if (t.clip_w <= 0) t.clip_w = t.width;
    if (t.clip_h <= 0) t.clip_h = t.height;
    // SetReadAddress: blended pixels (PIXC with the frame buffer as a source)
    // read another buffer than the one drawn into. Pebble Beach draws each
    // patch of its course into one buffer and then a shading polygon into the
    // display buffer that reads the patch from the first: read from the
    // display buffer instead, the shading landed on the sea image underneath
    // and the fairways came out blue. TDORT_OLD_READ_ADDRESS=1: ignore it.
    static const bool old_read = std::getenv("TDORT_OLD_READ_ADDRESS") != nullptr;
    if (!old_read)
        if (auto ra = read_address_.find(bitmap_item); ra != read_address_.end() && ra->second.first) {
            t.read_buffer = ra->second.first;
            t.read_width = int32_t(ra->second.second);
        }
    if (std::getenv("TDORT_DEBUG_DISPLAY")) rt.log("DrawCels(bitmap %d -> buffer %08X, ccb %08X)", bitmap_item, t.buffer, ccb);
    static const bool cel_trace = std::getenv("TDORT_CEL_TRACE") != nullptr;
    if (cel_trace)
        std::fprintf(stderr, "DrawCels bitmap %d buffer %08X %dx%d clip %d,%d %dx%d ccb %08X lr %08X (frame %u)\n", bitmap_item, t.buffer,
                     t.width, t.height, t.clip_x, t.clip_y, t.clip_w, t.clip_h, ccb, c.r[14], frame_no_);
    const uint64_t px0 = rt.gfx->pixels_written, cels0 = rt.gfx->cels_drawn;
    const uint64_t walked0 = rt.gfx->cels_walked, tex0 = rt.gfx->texels_mapped;
    rt.gfx->draw_cels(t, ccb);
    // DrawCels waits for the cel engine, and the engine holds the memory bus
    // while it works: the CPU loses the time the drawing takes. The engine
    // renders about 9 million pixels a second (Opera hardware specification,
    // cel engine chapter); a mapped cel (rotated, skewed or in perspective)
    // costs per opaque source texel, since the engine walks those one at a
    // time, and the list costs whichever count is larger, plus 64 CPU clocks
    // per CCB fetched. This is the Opera reference's model, which the
    // comparisons are measured against: with the old cost (half a clock per
    // pixel written), Escape from Monster Manor's 3D, whose walls squeeze
    // 300,000 to 600,000 texels a frame into 60,000 pixels, cost a fifth of
    // the console's time. TDORT_OLD_CEL_TIMING=1: the old cost
    // (TDORT_CEL_CYCLES=<CPU clocks per pixel> with it, 0 = drawing is free).
    static const bool old_timing = std::getenv("TDORT_OLD_CEL_TIMING") != nullptr;
    if (c.real_timing && !old_timing) {
        const uint64_t px = rt.gfx->pixels_written - px0, tex = rt.gfx->texels_mapped - tex0;
        const uint64_t work = std::max(px, tex);
        c.cycles += work * uint64_t(rt.cfg.cpu_hz) / 9000000u + (rt.gfx->cels_walked - walked0) * 64u;
        return 0;
    }
    static const double per_px = [] { const char* e = std::getenv("TDORT_CEL_CYCLES"); return e ? std::max(0.0, std::atof(e)) : 0.5; }();
    if (c.real_timing && per_px > 0)
        c.cycles += uint64_t(double(rt.gfx->pixels_written - px0) * per_px) + (rt.gfx->cels_drawn - cels0) * 40u;
    return 0;
}

// One pixel into a bitmap (LR form), clipped to its clip window; coordinates
// count from the clip origin, as for cels.
void Portfolio::plot(int32_t bitmap_item, int32_t x, int32_t y, uint16_t pen) {
    HleItem* bm = item(bitmap_item);
    if (!bm || bm->kind != ItemKind::Bitmap) return;
    const uint32_t buf = r32(bm->addr + bitmap::Buffer);
    const int32_t w = int32_t(r32(bm->addr + bitmap::Width)), h = int32_t(r32(bm->addr + bitmap::Height));
    const int32_t cx = int32_t(r32(bm->addr + bitmap::ClipX)), cy = int32_t(r32(bm->addr + bitmap::ClipY));
    int32_t cw = int32_t(r32(bm->addr + bitmap::ClipWidth)), ch = int32_t(r32(bm->addr + bitmap::ClipHeight));
    if (cw <= 0) cw = w; if (ch <= 0) ch = h;
    x += cx; y += cy;
    if (x < cx || y < cy || x >= std::min(cx + cw, w) || y >= std::min(cy + ch, h)) return;
    const uint32_t a = buf + uint32_t(((y >> 1) * w + x) * 4 + ((y & 1) ? 2 : 0));
    if (a < kRamEnd - 1) { rt.mem.ram[a] = uint8_t(pen >> 8); rt.mem.ram[a + 1] = uint8_t(pen); rt.mem.invalidate(a, 2); }
}

int32_t Portfolio::draw_text(uint32_t gc, int32_t bitmap_item, const std::vector<uint32_t>& text) {
    if (!gc) return kErrGrafBadPtr;
    HleItem* bm = item(bitmap_item);
    if (!bm || bm->kind != ItemKind::Bitmap) return kErrGrafBadItem;
    const uint16_t pen = uint16_t(r32(gc + kGcFGPen));
    const int32_t x_start = int32_t(r32(gc + kGcPenX));
    int32_t x = x_start, y = int32_t(r32(gc + kGcPenY));
    for (uint32_t ch : text) {
        if (ch == '\n') { x = x_start; y += 8; continue; }
        const uint8_t* g = kFont8x8[(ch >= 32 && ch < 127) ? ch - 32 : '?' - 32];
        for (int r = 0; r < 8; ++r)
            for (int b = 0; b < 8; ++b)
                if (g[r] & (0x80 >> b)) plot(bitmap_item, x + b, y + r, pen);
        x += 8;
    }
    w32(gc + kGcPenX, uint32_t(x)); w32(gc + kGcPenY, uint32_t(y));
    return 0;
}

void Portfolio::install_graphics() {
    std::map<int32_t, HleFn> v;
    v[gvCreateScreenGroup] = [this](Cpu*) { c.r[0] = uint32_t(create_screen_group(arg(0), arg(1))); };
    // As the folio does: a group can be added once and removed only when
    // added (GRAFERR_SGINUSE / SGNOTINUSE), by its owner or a task that opened
    // it. Both used to return 0 whatever was asked. TDORT_OLD_GFX_RULES=1.
    v[gvAddScreenGroup]    = [this](Cpu*) {
        if (old_gfx_rules()) { c.r[0] = 0; return; }
        HleItem* sg = item(int32_t(arg(0)));
        if (!sg || sg->kind != ItemKind::ScreenGroup) { refused("AddScreenGroup", "not a screen group"); c.r[0] = uint32_t(kErrGrafBadItem); return; }
        if (!may_use(*sg)) { refused("AddScreenGroup", "group not owned or opened"); c.r[0] = uint32_t(kErrGrafNotOwner); return; }
        if (!sg_added_.insert(sg->num).second) { refused("AddScreenGroup", "already added"); c.r[0] = uint32_t(kErrGrafSgInUse); return; }
        c.r[0] = 0;
    };
    v[gvRemoveScreenGroup] = [this](Cpu*) {
        if (old_gfx_rules()) { c.r[0] = 0; return; }
        HleItem* sg = item(int32_t(arg(0)));
        if (!sg || sg->kind != ItemKind::ScreenGroup) { refused("RemoveScreenGroup", "not a screen group"); c.r[0] = uint32_t(kErrGrafBadItem); return; }
        if (!may_use(*sg)) { refused("RemoveScreenGroup", "group not owned or opened"); c.r[0] = uint32_t(kErrGrafNotOwner); return; }
        if (!sg_added_.erase(sg->num)) { refused("RemoveScreenGroup", "not added"); c.r[0] = uint32_t(kErrGrafSgNotInUse); return; }
        c.r[0] = 0;
    };
    v[gvDeleteScreenGroup] = [this](Cpu*) {
        cascade_screens_ = true;    // the group's screens, VDLs and OS-made bitmaps go too (see delete_item)
        c.r[0] = uint32_t(delete_item(int32_t(arg(0))));
        cascade_screens_ = false;
    };
    v[gvDisplayScreen]     = [this](Cpu*) { c.r[0] = uint32_t(display_screen(int32_t(arg(0)), int32_t(arg(1)))); };
    v[gvGetPixelAddress]   = [this](Cpu*) {                // GetPixelAddress(screen or bitmap, x, y)
        c.r[0] = pixel_address(int32_t(arg(0)), int32_t(arg(1)), int32_t(arg(2)));
    };
    // ReadPixel / WritePixel, as the folio does: a bitmap (BADITEM
    // otherwise); a pixel outside the clip window's width and height gives
    // GRAFERR_COORDRANGE (ReadPixel used to return 0, WritePixel to ignore
    // it); WritePixel needs the bitmap to be the caller's or opened by it and
    // moves the pen to the pixel. TDORT_OLD_GFX_RULES=1: as before.
    v[gvReadPixel]         = [this](Cpu*) {                // ReadPixel(bitmap, gc, x, y)
        const uint32_t a = pixel_address(int32_t(arg(0)), int32_t(arg(2)), int32_t(arg(3)));
        if (!old_gfx_rules() && !a) {
            const HleItem* bm = item(int32_t(arg(0)));
            c.r[0] = uint32_t(bm && bm->kind == ItemKind::Bitmap ? kErrGrafCoordRange : kErrGrafBadItem);
            return;
        }
        c.r[0] = a && guest_range_ok(a, 2) ? uint32_t(rt.mem.ram[a] << 8 | rt.mem.ram[a + 1]) : 0;
    };
    v[gvWritePixel]        = [this](Cpu*) {                // WritePixel(bitmap, gc, x, y): foreground pen
        if (!old_gfx_rules()) {
            const HleItem* bm = item(int32_t(arg(0)));
            if (!bm || bm->kind != ItemKind::Bitmap) { c.r[0] = uint32_t(kErrGrafBadItem); return; }
            if (!may_use(*bm)) { refused("WritePixel", "bitmap not owned or opened"); c.r[0] = uint32_t(kErrGrafNotOwner); return; }
        }
        const uint32_t a = pixel_address(int32_t(arg(0)), int32_t(arg(2)), int32_t(arg(3)));
        if (!old_gfx_rules()) {
            if (!a) { c.r[0] = uint32_t(kErrGrafCoordRange); return; }
            if (arg(1)) { w32(arg(1) + kGcPenX, arg(2)); w32(arg(1) + kGcPenY, arg(3)); }
        }
        const uint32_t pen = arg(1) ? r32(arg(1) + kGcFGPen) : 0x7FFF;   // GrafCon: Node, then gc_FGPen
        if (a && guest_range_ok(a, 2)) { rt.mem.ram[a] = uint8_t(pen >> 8); rt.mem.ram[a + 1] = uint8_t(pen); rt.mem.invalidate(a, 2); }
        c.r[0] = 0;
    };
    // Display lists (VDLs). A VDL starts with a control word, then the address
    // of the frame buffer to show; games point screens at their own buffers
    // this way (Slam 'n Jam's movie player). Colours are not modelled.
    v[gvSubmitVDL]         = [this](Cpu*) {                // SubmitVDL(vdl, length, type) -> item
        HleItem& it = new_item(ItemKind::Generic, kSubsysGraphics, 6, 16, "VDL");
        vdl_buffer_[it.num] = arg(0) && guest_range_ok(arg(0), 8) ? r32(arg(0) + 4) : 0;
        // A list is a chain of entries (control word with the line count,
        // the buffer, the previous field's buffer, the link to the next entry
        // counted from after those four words, then its colour and control
        // words). The picture is the first entry that shows memory, from the
        // line the entries before it end on, and the entries after it that
        // carry on in the same memory. Real Doom (a homebrew build of 3DO
        // Doom) leaves 20 lines blank, then 160 lines of view and 38 of
        // status bar from one buffer; read from the first entry (address 0)
        // its screen stayed black. TDORT_OLD_VDL_BANDS=1: the first entry's
        // buffer, from the top.
        static const bool old_bands = std::getenv("TDORT_OLD_VDL_BANDS") != nullptr;
        // Entries further down that show other memory are shown too. Real
        // Doom plays its episode film through a list of 200 lines from the
        // screen and 40 from a strip elsewhere; shown as 240 lines of the
        // screen, the bottom of each frame was the top of the next screen.
        // TDORT_OLD_VDL_STRIPS=1: only the first entry's memory.
        static const bool old_strips = std::getenv("TDORT_OLD_VDL_STRIPS") != nullptr;
        // A list may have an entry for every line, each with its own colours:
        // up to 288 entries are read. Virtuoso and National/Panasonic
        // Collection send 239, from the second line of the buffer (its address
        // ends in 2: lines share memory in pairs); read up to 64, all below
        // the top quarter of the screen was black. Lines are followed one by
        // one, so such a list is one picture, moved up a line (top -1).
        // TDORT_OLD_VDL_LINES=1: 64 entries, in whole line pairs.
        static const bool old_lines = std::getenv("TDORT_OLD_VDL_LINES") != nullptr;
        const int max_entries = old_lines ? 64 : 288;
        auto line_after = [](uint32_t at, uint32_t count) {     // the address `count` lines further down
            if (old_lines) return at + count * 640;
            const uint32_t l = count + ((at & 2) ? 1 : 0);
            return (at & ~2u) + (l >> 1) * 1280 + ((l & 1) ? 2 : 0);
        };
        if (!old_bands && !old_strips && arg(0) && vdl_buffer_[it.num] != 0) {
            std::vector<std::array<uint32_t, 3>> more;
            uint32_t e = arg(0), next_at = 0;
            int32_t line = 0, first_lines = 0;
            for (int n = 0; n < max_entries && guest_range_ok(e, 16); ++n) {
                const uint32_t ctrl = r32(e), cur = r32(e + 4), link = r32(e + 12);
                const int32_t count = int32_t(ctrl & 0x1FF);
                if (n == 0) { first_lines = count; next_at = line_after(cur, uint32_t(count)); }
                else if (cur && count && cur == next_at && more.empty()) { first_lines += count; next_at = line_after(next_at, uint32_t(count)); }
                else if (cur && count && !more.empty() && cur == line_after(more.back()[2], more.back()[1])) more.back()[1] += uint32_t(count);
                else if (cur && count) more.push_back({uint32_t(line), uint32_t(count), cur});
                line += count;
                if (!link || line >= 288) break;
                const uint32_t ne = (ctrl & 0x40000) ? e + 16 + link : link;   // relative or absolute link
                if (ne == e || !guest_range_ok(ne, 16)) break;
                e = ne;
            }
            const bool odd = !old_lines && (vdl_buffer_[it.num] & 2) && first_lines > 0;
            if (odd) {
                vdl_buffer_[it.num] &= ~2u;
                vdl_band_[it.num] = {-1, first_lines + 1};
            }
            if (!more.empty() && first_lines > 0) {
                if (!odd) vdl_band_[it.num] = {0, first_lines};
                vdl_more_[it.num] = std::move(more);
                if (rt.cfg.trace) rt.log("SubmitVDL: shows %08X for %d lines, then %zu more strip(s)", vdl_buffer_[it.num], first_lines, vdl_more_[it.num].size());
            }
        }
        if (!old_bands && arg(0) && vdl_buffer_[it.num] == 0) {
            uint32_t e = arg(0), buf = 0, next_at = 0;
            int32_t line = 0, top = 0, lines = 0;
            for (int n = 0; n < max_entries && guest_range_ok(e, 16); ++n) {
                const uint32_t ctrl = r32(e), cur = r32(e + 4), link = r32(e + 12);
                const int32_t count = int32_t(ctrl & 0x1FF);
                if (!buf && cur) { buf = cur; top = line; lines = count; next_at = line_after(cur, uint32_t(count)); }
                else if (buf && cur == next_at && count) { lines += count; next_at = line_after(next_at, uint32_t(count)); }
                else if (buf) break;
                line += count;
                if (!link || link > 0x10000 || line >= 288) break;
                e += 16 + link;
            }
            if (buf && lines > 0) {
                vdl_buffer_[it.num] = buf;
                vdl_band_[it.num] = {top, lines};
                rt.log("SubmitVDL: shows %08X from line %d for %d lines", buf, top, lines);
            }
        }
        // The system copies the list when it is submitted, so its colours are
        // read now. Wing Commander III's movies only look right through the
        // table their VDL loads. TDORT_NO_VDL_CLUT=1: ignore VDL colours.
        static const bool no_clut = std::getenv("TDORT_NO_VDL_CLUT") != nullptr;
        if (!no_clut) {
            std::vector<uint32_t> t = parse_vdl_clut(arg(0), arg(1));
            if (!t.empty()) vdl_clut_[it.num] = std::move(t);
        }
        c.r[0] = uint32_t(it.num);
    };
    v[gvSetVDL]            = [this](Cpu*) {                // SetVDL(screen, vdl item) -> previous VDL
        const int32_t scr = int32_t(arg(0)), vdl = int32_t(arg(1));
        if (!old_gfx_rules()) {                             // as the folio does: a screen the caller owns or opened
            const HleItem* si = item(scr);
            if (!si || si->kind != ItemKind::Screen) { c.r[0] = uint32_t(kErrGrafBadItem); return; }
            if (!may_use(*si)) { refused("SetVDL", "screen not owned or opened"); c.r[0] = uint32_t(kErrGrafNotOwner); return; }
        }
        // A screen comes with the VDL CreateScreenGroup made for it, and SetVDL
        // returns that item the first time; handing it back restores the
        // screen's own display (its bitmap, standard colours). Dragon Lore puts
        // its movie VDLs back that way; with 0 returned it "restored" 0, the
        // movie's colour table stayed and the menus were garbled.
        // TDORT_OLD_SETVDL=1: return 0 for a screen without a custom VDL.
        static const bool old_setvdl = std::getenv("TDORT_OLD_SETVDL") != nullptr;
        int32_t old = 0;
        if (auto o = screen_vdl_.find(scr); o != screen_vdl_.end()) old = o->second;
        else if (!old_setvdl && item(scr) && item(scr)->kind == ItemKind::Screen) {
            auto d = screen_default_vdl_.find(scr);
            if (d == screen_default_vdl_.end()) {
                HleItem& it = new_item(ItemKind::Generic, kSubsysGraphics, 6, 16, "VDL");
                d = screen_default_vdl_.emplace(scr, it.num).first;
            }
            old = d->second;
        }
        if (!old_setvdl) {
            auto d = screen_default_vdl_.find(scr);
            if (d != screen_default_vdl_.end() && d->second == vdl) {
                screen_vdl_.erase(scr);
                screen_vdl_buffer_.erase(scr);
                c.r[0] = uint32_t(old);
                return;
            }
        }
        auto b = vdl_buffer_.find(vdl);
        if (b != vdl_buffer_.end() && b->second && guest_range_ok(b->second, 4)) {
            screen_vdl_[scr] = vdl;
            screen_vdl_buffer_[scr] = b->second;
            // The list takes effect on the screen being shown without another
            // DisplayScreen: Real Doom sets its lists after its last one.
            static const bool old_bands = std::getenv("TDORT_OLD_VDL_BANDS") != nullptr;
            if (!old_bands && scr == shown_screen_ && vdl_band_.count(vdl)) display_screen(scr, 0);
        }
        c.r[0] = uint32_t(old);
    };
    v[gvModifyVDL]         = [this](Cpu*) { c.r[0] = 0; };
    // FillRect(bitmap, GrafCon*, Rect*): the rectangle, edges included, in the
    // GrafCon's foreground pen (its first field), clipped to the clip window.
    // Escape from Monster Manor paints its floor and ceiling this way.
    v[-34]                 = [this](Cpu*) {
        static const bool old_prims = std::getenv("TDORT_OLD_GFX_PRIMS") != nullptr;
        if (!old_prims) {                                   // FillRect(bitmap, gc, rect) as the folio does it
            if (!arg(1) || !arg(2)) { c.r[0] = uint32_t(kErrGrafBadPtr); return; }
            int32_t l = int32_t(r32(arg(2))), t = int32_t(r32(arg(2) + 4)), r = int32_t(r32(arg(2) + 8)), b = int32_t(r32(arg(2) + 12));
            if (l > r) std::swap(l, r);
            if (t > b) std::swap(t, b);
            ++r; ++b;
            const int32_t x = l << 16, y = t << 16;
            c.r[0] = uint32_t(draw_prim_cel(int32_t(arg(0)), r32(arg(1) + kGcFGPen), x, y, ((r << 16) - x) << 4, 0, 0, (b << 16) - y));
            return;
        }
        HleItem* bm = item(int32_t(arg(0)));
        if (!bm || bm->kind != ItemKind::Bitmap || !arg(2)) { c.r[0] = uint32_t(kErrGrafBadItem); return; }
        const uint32_t buf = r32(bm->addr + bitmap::Buffer);
        const int32_t w = int32_t(r32(bm->addr + bitmap::Width)), h = int32_t(r32(bm->addr + bitmap::Height));
        int32_t cx = int32_t(r32(bm->addr + bitmap::ClipX)), cy = int32_t(r32(bm->addr + bitmap::ClipY));
        int32_t cw = int32_t(r32(bm->addr + bitmap::ClipWidth)), ch = int32_t(r32(bm->addr + bitmap::ClipHeight));
        if (cw <= 0) cw = w; if (ch <= 0) ch = h;
        const uint16_t pen = uint16_t(arg(1) ? r32(arg(1) + kGcFGPen) : 0);   // GrafCon: Node, then the pens
        const int32_t x0 = std::max(int32_t(r32(arg(2))) + cx, cx), y0 = std::max(int32_t(r32(arg(2) + 4)) + cy, cy);
        const int32_t x1 = std::min(int32_t(r32(arg(2) + 8)) + cx, std::min(cx + cw, w) - 1);
        const int32_t y1 = std::min(int32_t(r32(arg(2) + 12)) + cy, std::min(cy + ch, h) - 1);
        for (int32_t y = y0; y <= y1; ++y)
            for (int32_t x = x0; x <= x1; ++x) {
                const uint32_t a = buf + uint32_t(((y >> 1) * w + x) * 4 + ((y & 1) ? 2 : 0));   // LR form
                if (a < kRamEnd - 1) { rt.mem.ram[a] = uint8_t(pen >> 8); rt.mem.ram[a + 1] = uint8_t(pen); }
            }
        if (x1 >= x0 && y1 >= y0) rt.mem.invalidate(buf, uint32_t(w * h * 2));
        c.r[0] = 0;
    };
    // The clip window of a bitmap. Its origin is also where cel coordinates
    // start: a 3D view sets it to the screen's centre and draws around (0,0)
    // (Escape from Monster Manor's walls). As in the graphics folio, a window
    // that would not fit inside the bitmap is refused with GRAFERR_BADCLIP and
    // nothing changes: Wolfenstein 3D calls SetClipWidth(bitmap, 0), which the
    // console ignores; clamping it to 1 pixel hid its whole 3D view.
    // TDORT_OLD_CLIP=1 brings back the old clamping.
    static const bool old_clip = std::getenv("TDORT_OLD_CLIP") != nullptr;
    v[gvSetClipOrigin]     = [this](Cpu*) {                // SetClipOrigin(bitmap, x, y)
        HleItem* bm = item(int32_t(arg(0)));
        if (std::getenv("TDORT_CEL_TRACE")) std::fprintf(stderr, "SetClipOrigin(bitmap %d, x %d, y %d)\n", int32_t(arg(0)), int32_t(arg(1)), int32_t(arg(2)));
        if (!bm || bm->kind != ItemKind::Bitmap) { c.r[0] = uint32_t(kErrGrafBadItem); return; }
        const int32_t w = int32_t(r32(bm->addr + bitmap::Width)), h = int32_t(r32(bm->addr + bitmap::Height));
        const int32_t cw = int32_t(r32(bm->addr + bitmap::ClipWidth)), ch = int32_t(r32(bm->addr + bitmap::ClipHeight));
        int32_t x = int32_t(arg(1)), y = int32_t(arg(2));
        if (old_clip) {
            if (x < 0 || y < 0 || x >= w || y >= h) { c.r[0] = uint32_t(kErrGrafBadPtr); return; }
            w32(bm->addr + bitmap::ClipX, uint32_t(x)); w32(bm->addr + bitmap::ClipY, uint32_t(y));
            if (cw > w - x) w32(bm->addr + bitmap::ClipWidth, uint32_t(w - x));
            if (ch > h - y) w32(bm->addr + bitmap::ClipHeight, uint32_t(h - y));
            c.r[0] = 0;
            return;
        }
        y &= ~1;                                           // the folio rounds Y down to an even line
        if (x < 0 || x + cw > w || y < 0 || y + ch > h) { c.r[0] = uint32_t(kErrGrafBadClip); return; }
        w32(bm->addr + bitmap::ClipX, uint32_t(x)); w32(bm->addr + bitmap::ClipY, uint32_t(y));
        c.r[0] = 0;
    };
    v[gvSetClipWidth]      = [this](Cpu*) {                // SetClipWidth(bitmap, width)
        HleItem* bm = item(int32_t(arg(0)));
        if (std::getenv("TDORT_CEL_TRACE")) std::fprintf(stderr, "SetClipWidth(bitmap %d, %d) from %08X\n", int32_t(arg(0)), int32_t(arg(1)), c.r[14]);
        if (!bm || bm->kind != ItemKind::Bitmap) { c.r[0] = uint32_t(kErrGrafBadItem); return; }
        if (!old_gfx_rules() && !may_use(*bm)) { refused("SetClipWidth", "bitmap not owned or opened"); c.r[0] = uint32_t(kErrGrafNotOwner); return; }
        const int32_t room = int32_t(r32(bm->addr + bitmap::Width)) - int32_t(r32(bm->addr + bitmap::ClipX));
        const int32_t v = int32_t(arg(1));
        if (old_clip) { w32(bm->addr + bitmap::ClipWidth, uint32_t(std::clamp<int32_t>(v, 1, std::max(1, room)))); c.r[0] = 0; return; }
        if (v <= 0 || v > room) { c.r[0] = uint32_t(kErrGrafBadClip); return; }
        w32(bm->addr + bitmap::ClipWidth, uint32_t(v));
        c.r[0] = 0;
    };
    v[gvSetClipHeight]     = [this](Cpu*) {                // SetClipHeight(bitmap, height)
        HleItem* bm = item(int32_t(arg(0)));
        if (std::getenv("TDORT_CEL_TRACE")) std::fprintf(stderr, "SetClipHeight(bitmap %d, %d)\n", int32_t(arg(0)), int32_t(arg(1)));
        if (!bm || bm->kind != ItemKind::Bitmap) { c.r[0] = uint32_t(kErrGrafBadItem); return; }
        if (!old_gfx_rules() && !may_use(*bm)) { refused("SetClipHeight", "bitmap not owned or opened"); c.r[0] = uint32_t(kErrGrafNotOwner); return; }
        const int32_t room = int32_t(r32(bm->addr + bitmap::Height)) - int32_t(r32(bm->addr + bitmap::ClipY));
        const int32_t v = int32_t(arg(1));
        if (old_clip) { w32(bm->addr + bitmap::ClipHeight, uint32_t(std::clamp<int32_t>(v, 1, std::max(1, room)))); c.r[0] = 0; return; }
        if (v <= 0 || v > room) { c.r[0] = uint32_t(kErrGrafBadClip); return; }
        w32(bm->addr + bitmap::ClipHeight, uint32_t(v));
        c.r[0] = 0;
    };
    v[gvDrawCels]          = [this](Cpu*) { c.r[0] = uint32_t(draw_cels_checked(int32_t(arg(0)), arg(1))); };
    v[gvDrawScreenCels]    = [this](Cpu*) { c.r[0] = uint32_t(draw_screen_cels_checked(int32_t(arg(0)), arg(1))); };
    // Screen colours (TDORT_OLD_SCREENCOLORS=1: accepted and ignored, as before).
    static const bool old_colors = std::getenv("TDORT_OLD_SCREENCOLORS") != nullptr;
    if (!old_colors) {
        v[gvSetScreenColors] = [this](Cpu*) {
            const uint32_t p = arg(1);
            const int32_t n = int32_t(arg(2));
            if (n > 0 && (n > 4096 || !guest_range_ok(p, uint32_t(n) * 4))) { c.r[0] = uint32_t(kErrGrafBadPtr); return; }
            std::vector<uint32_t> e;
            for (int32_t k = 0; k < n; ++k) e.push_back(r32(p + 4 * uint32_t(k)));
            c.r[0] = uint32_t(set_screen_colors(int32_t(arg(0)), e));
        };
        v[gvSetScreenColor]  = [this](Cpu*) { c.r[0] = uint32_t(set_screen_colors(int32_t(arg(0)), {arg(1)})); };
        v[gvResetScreenColors] = [this](Cpu*) {
            const int32_t s = int32_t(arg(0));
            HleItem* scr = item(s);
            if (!scr || scr->kind != ItemKind::Screen) { c.r[0] = uint32_t(kErrGrafBadItem); return; }
            if (!old_gfx_rules() && !may_use(*scr)) { refused("ResetScreenColors", "screen not owned or opened"); c.r[0] = uint32_t(kErrGrafNotOwner); return; }
            screen_pal_.erase(s);
            screen_clut_.erase(s);
            if (s == shown_screen_) apply_display_clut();
            c.r[0] = 0;
        };
    }
    // SetCEControl(bitmap, word, mask): the bitmap's cel engine control word
    // (bm_CEControl) takes the masked bits, as in the folio; it starts as
    // CECONTROL_DEFAULT. The cel engine here draws as with the default (a
    // game drawing with other bits is logged once). Before, the call was
    // accepted and nothing stored. TDORT_OLD_GFX_RULES=1: as before.
    if (!old_gfx_rules()) v[gvSetCEControl] = [this](Cpu*) {
        HleItem* bm = item(int32_t(arg(0)));
        if (!bm || bm->kind != ItemKind::Bitmap) { c.r[0] = uint32_t(kErrGrafBadItem); return; }
        if (!may_use(*bm)) { refused("SetCEControl", "bitmap not owned or opened"); c.r[0] = uint32_t(kErrGrafNotOwner); return; }
        const uint32_t cur_ce = r32(bm->addr + bitmap::CEControl);
        w32(bm->addr + bitmap::CEControl, (cur_ce & ~arg(2)) | (arg(1) & arg(2)));
        c.r[0] = 0;
    };
    // EnableHAvg / EnableVAvg (screen): the console's display blends each pixel with
    // its neighbours across / down. Road Rash turns both on for its movies, which are
    // dithered for it: ignored, the dither showed as a grid of blocks at 2x-4x. Kept per
    // screen; the smooth enlargement of pictures a game writes itself does the blend
    // (Gfx::set_display_avg). TDORT_OLD_DISPLAY_AVG=1: the calls are accepted and ignored.
    static const bool old_avg = std::getenv("TDORT_OLD_DISPLAY_AVG") != nullptr;
    if (!old_avg)
        for (const auto& [vec, bit, on] : std::initializer_list<std::tuple<int32_t, int, bool>>{
                 {gvEnableHAvg, 1, true}, {gvDisableHAvg, 1, false}, {gvEnableVAvg, 2, true}, {gvDisableVAvg, 2, false}})
            v[vec] = [this, bit = bit, on = on](Cpu*) {   // copies: capturing bindings needs C++20
                const int32_t scr = int32_t(arg(0));
                HleItem* it = item(scr);
                if (!it || it->kind != ItemKind::Screen) { c.r[0] = uint32_t(kErrGrafBadItem); return; }
                int& a = screen_avg_[scr];
                a = on ? (a | bit) : (a & ~bit);
                if (scr == shown_screen_) apply_display_clut();
                c.r[0] = 0;
            };
    for (int32_t ok : {gvSetCEControl, gvSetCEWatchdog, gvResetScreenColors, gvSetScreenColor, gvSetScreenColors,
                       gvEnableVAvg, gvDisableVAvg, gvEnableHAvg, gvDisableHAvg, gvSetVBLAttrs, gvGetVBLAttrs})
        if (!v.count(ok)) v[ok] = [this, ok](Cpu*) {
            if (rt.cfg.trace) rt.log("Graphics[%d] accepted", ok);
            c.r[0] = 0;
        };
    // MapCel(ccb, Point quad[4]): sets the cel's position and slopes so its
    // corners land on the quad (top-left, top-right, bottom-right, bottom-left),
    // using the CCB's width and height. Row v starts at XY + v*VD and steps
    // by HD + v*HDD; solving for the four corners gives the fields below
    // (HD, HDD in 12.20 fixed point, VD and the position in 16.16).
    v[gvMapSprite] = [this](Cpu*) {
        const uint32_t ccbp = arg(0), q = arg(1);
        const int64_t w = std::max<int32_t>(1, int32_t(r32(ccbp + ccb::Width)));
        const int64_t h = std::max<int32_t>(1, int32_t(r32(ccbp + ccb::Height)));
        int64_t x[4], y[4];
        for (int i = 0; i < 4; ++i) { x[i] = int32_t(r32(q + i * 8)); y[i] = int32_t(r32(q + i * 8 + 4)); }
        w32(ccbp + ccb::XPos, uint32_t(int32_t(x[0] << 16)));
        w32(ccbp + ccb::YPos, uint32_t(int32_t(y[0] << 16)));
        w32(ccbp + ccb::HDX,  uint32_t(int32_t(((x[1] - x[0]) << 20) / w)));
        w32(ccbp + ccb::HDY,  uint32_t(int32_t(((y[1] - y[0]) << 20) / w)));
        w32(ccbp + ccb::VDX,  uint32_t(int32_t(((x[3] - x[0]) << 16) / h)));
        w32(ccbp + ccb::VDY,  uint32_t(int32_t(((y[3] - y[0]) << 16) / h)));
        w32(ccbp + ccb::HDDX, uint32_t(int32_t(((x[2] - x[3] - x[1] + x[0]) << 20) / (w * h))));
        w32(ccbp + ccb::HDDY, uint32_t(int32_t(((y[2] - y[3] - y[1] + y[0]) << 20) / (w * h))));
    };
    // SetReadAddress(bitmap, buffer, width) / ResetReadAddress(bitmap): where the
    // cel engine reads the background for blended pixels (see draw_cels).
    v[gvSetReadAddress] = [this](Cpu*) { read_address_[int32_t(arg(0))] = {arg(1), arg(2)}; c.r[0] = 0; };
    v[gvResetReadAddress] = [this](Cpu*) { read_address_.erase(int32_t(arg(0))); c.r[0] = 0; };
    // QueryGraphics(tag, ret) / QueryGraphicsList(tags): facts about the display.
    // An NTSC console (60 fields a second), or PAL (50) for a PAL disc
    // (game.cfg display=pal): Way of the Warrior's European disc asks for the
    // field rate and refuses to run at 60. The default size stays 320x240 in
    // both: that is the picture the window shows.
    auto query = [this](uint32_t tag, uint32_t& out) -> bool {
        const bool pal = rt.cfg.refresh_hz == 50;
        switch (tag) {
            case 1: out = rt.cfg.refresh_hz; return true;  // QUERYGRAF_TAG_FIELDFREQ
            case 2: out = field_us(); return true;         // FIELDTIME (microseconds)
            case 3: out = frame_no_; return true;          // FIELDCOUNT
            case 4: out = 320; return true;                // DEFAULTWIDTH
            case 5: out = 240; return true;                // DEFAULTHEIGHT
            case 6: out = pal ? 2 : 1; return true;        // DEFAULTDISPLAYTYPE: DI_TYPE_PAL1 or DI_TYPE_NTSC
            default: return false;
        }
    };
    v[gvQueryGraphics] = [this, query](Cpu*) {
        uint32_t val = 0;
        if (!query(arg(0), val)) { c.r[0] = uint32_t(kErrNotSupported); return; }
        if (guest_range_ok(arg(1), 4)) w32(arg(1), val);
        c.r[0] = 0;
    };
    v[gvQueryGraphicsList] = [this, query](Cpu*) {
        int32_t err = 0;
        each_tag(arg(0), [&](uint32_t t, uint32_t a) {
            uint32_t val = 0;
            if (!query(t, val)) { err = kErrNotSupported; return; }
            if (guest_range_ok(a, 4)) w32(a, val);
        });
        c.r[0] = uint32_t(err);
    };
    // ---- pens, lines and text. GrafCon = { Node (20 bytes), FGPen, BGPen, PenX, PenY, Flags }.
    v[gvSetFGPen] = [this](Cpu*) { if (arg(0)) w32(arg(0) + kGcFGPen, arg(1)); };          // SetFGPen(gc, color)
    v[gvSetBGPen] = [this](Cpu*) { if (arg(0)) w32(arg(0) + kGcBGPen, arg(1)); };          // SetBGPen(gc, color)
    v[gvMoveTo]   = [this](Cpu*) { if (arg(0)) { w32(arg(0) + kGcPenX, arg(1)); w32(arg(0) + kGcPenY, arg(2)); } };
    // DrawTo(bitmap, gc, x, y): a line in the foreground pen from the pen
    // position to (x, y), which becomes the new pen position.
    v[gvDrawTo] = [this](Cpu*) {
        const uint32_t gc = arg(1);
        if (!gc) { c.r[0] = uint32_t(kErrGrafBadPtr); return; }
        // The folio draws the line as a skewed one-pixel cel, and so do we now
        // that skewed cels are drawn row by row (see Gfx::fill_quad): Battle
        // Chess's selection outline has the console's two-pixel-thick slanted
        // edges. Plain line drawing gave one-pixel lines with steps.
        // TDORT_OLD_DRAWTO=1: plain line drawing, as before.
        static const bool cel_drawto = std::getenv("TDORT_OLD_DRAWTO") == nullptr;
        if (cel_drawto) {                                   // as the folio does it: a skewed one-pixel cel
            const int32_t px = int32_t(r32(gc + kGcPenX)), py = int32_t(r32(gc + kGcPenY));
            const int32_t x = int32_t(arg(2)), y = int32_t(arg(3));
            int32_t xpos, ypos, vdx, vdy, hdx, hdy;
            if (y >= py) { xpos = px << 16; vdx = (x << 16) - xpos; ypos = py << 16; vdy = (y << 16) - ypos; }
            else         { xpos = x << 16;  vdx = (px << 16) - xpos; ypos = y << 16;  vdy = (py << 16) - ypos; }
            const int32_t adx = vdx < 0 ? -vdx : vdx;
            if (adx >= vdy) {
                hdx = 0; hdy = -(1 << 20); vdy += 1 << 16;
                if (vdx >= 0) vdx += 1 << 16; else { vdx -= 1 << 16; xpos += 1 << 16; }
            } else {
                hdx = 1 << 20; hdy = 0;
                vdx += vdx >= 0 ? (1 << 16) : -(1 << 16);
                vdy += 1 << 16;
            }
            w32(gc + kGcPenX, uint32_t(x)); w32(gc + kGcPenY, uint32_t(y));
            c.r[0] = uint32_t(draw_prim_cel(int32_t(arg(0)), r32(gc + kGcFGPen), xpos, ypos, hdx, hdy, vdx, vdy));
            return;
        }
        int32_t x0 = int32_t(r32(gc + kGcPenX)), y0 = int32_t(r32(gc + kGcPenY));
        const int32_t x1 = int32_t(arg(2)), y1 = int32_t(arg(3));
        const uint16_t pen = uint16_t(r32(gc + kGcFGPen));
        const int32_t dx = std::abs(x1 - x0), dy = -std::abs(y1 - y0), sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1;
        int32_t err = dx + dy;
        for (int guard = 0; guard < 4096; ++guard) {
            plot(int32_t(arg(0)), x0, y0, pen);
            if (x0 == x1 && y0 == y1) break;
            const int32_t e2 = 2 * err;
            if (e2 >= dy) { err += dy; x0 += sx; }
            if (e2 <= dx) { err += dx; y0 += sy; }
        }
        w32(gc + kGcPenX, uint32_t(x1)); w32(gc + kGcPenY, uint32_t(y1));
        c.r[0] = 0;
    };
    // DrawChar(gc, bitmap, char) / DrawText8(gc, bitmap, text) / DrawText16(gc, bitmap, text):
    // the built-in 8x8 font in the foreground pen, at the pen position (top
    // left), which moves on by 8 pixels per character.
    v[gvDrawChar]   = [this](Cpu*) { c.r[0] = uint32_t(draw_text(arg(0), int32_t(arg(1)), {arg(2)})); };
    v[gvDrawText8]  = [this](Cpu*) {
        std::vector<uint32_t> t;
        for (uint32_t a = arg(2); a && guest_range_ok(a, 1) && r8(a) && t.size() < 4096; ++a) t.push_back(r8(a));
        c.r[0] = uint32_t(draw_text(arg(0), int32_t(arg(1)), t));
    };
    v[gvDrawText16] = [this](Cpu*) {
        std::vector<uint32_t> t;
        for (uint16_t ch : read_ustr(arg(2))) t.push_back(ch);
        c.r[0] = uint32_t(draw_text(arg(0), int32_t(arg(1)), t));
    };
    // Font: { uint8 height, uint8 flags, CCB *ccb, FontEntry *entries }.
    font_ = rt.hle_alloc(12);
    w8(font_, 8); w8(font_ + 1, 0x01 /*FONT_ASCII*/);
    v[gvGetCurrentFont]    = [this](Cpu*) { c.r[0] = font_; };
    v[gvSetCurrentFontCCB] = [this](Cpu*) { w32(font_ + 4, arg(0)); c.r[0] = 0; };
    v[gvResetFont]         = [this](Cpu*) { w32(font_ + 4, 0); c.r[0] = 0; };
    // ReadCLUTColor(index): the default colour table, a linear ramp.
    v[gvReadVDLColor] = [this](Cpu*) {
        const uint32_t i = arg(0) & 31, val = (i << 3) | (i >> 2);
        c.r[0] = (val << 16) | (val << 8) | val;
    };
    // GetFirstDisplayInfo(): the first DisplayInfo (a Node, then a tag list) of
    // the OS's list of display types, as a console builds it at start-up: NTSC
    // alone on an NTSC machine, PAL narrow and PAL wide on a PAL one. The SDK's
    // CreateBasicDisplay takes the screen height from it and keeps 200 lines
    // when it finds nothing; with no list it read whatever lay at address 0.
    // Blackthorne's 3DO port got 200-line screens, rejected its 320x240 menu
    // pictures and stopped on "MENU LOAD FAILED". Heights follow QueryGraphics'
    // DEFAULTHEIGHT (320x240 is the picture the window shows), so a PAL disc
    // is told 240 too. TDORT_OLD_DISPLAYINFO=1: return 0 as before.
    {
        const bool pal = rt.cfg.refresh_hz == 50;
        const uint32_t di_list = rt.hle_alloc(list::Size);
        list_init(di_list, guest_string("DisplayInfo list"));
        struct Di { uint32_t type, width, fieldtime, freq; const char* name; };
        const Di ntsc[] = {{1, 320, 16684, 60, "NTSC"}};
        const Di pals[] = {{2, 320, 20000, 50, "PAL (Narrow)"}, {3, 384, 20000, 50, "PAL"}};
        auto add = [&](const Di& d) {
            const uint32_t tags[][2] = {{1, d.type}, {2, d.width}, {3, 240}, {4, d.fieldtime}, {5, d.freq},
                                        {6, 0x10000}, {7, 1}, {8, 1}, {11, guest_string(d.name)}, {0, 0}};
            const uint32_t n = rt.hle_alloc(20 + sizeof tags);
            w8(n + node::SubsysType, kSubsysGraphics);
            w32(n + node::Size, 20 + sizeof tags);
            w32(n + node::Name, guest_string(d.name));
            for (size_t i = 0; i < std::size(tags); ++i) { w32(n + 20 + 8 * i, tags[i][0]); w32(n + 24 + 8 * i, tags[i][1]); }
            list_add_tail(di_list, n);
        };
        if (pal) for (const Di& d : pals) add(d); else for (const Di& d : ntsc) add(d);
        static const bool old_di = std::getenv("TDORT_OLD_DISPLAYINFO") != nullptr;
        const uint32_t first = old_di ? 0 : r32(di_list + list::Head);
        v[gvGetFirstDisplayInfo] = [this, first](Cpu*) { c.r[0] = first; };
    }
    v[gvDisplayOverlay] = [this](Cpu*) { c.r[0] = uint32_t(kErrNotSupported); };                // overlays: not available
    graphics_base_ = make_folio("Graphics", kSubsysGraphics, 128, v);
    // Most graphics calls also exist as SWIs; programs built with SDKs that call
    // them directly reach the same code (SWI number -> vector, from the OS's tables).
    static const std::pair<uint32_t, int32_t> swi_vec[] = {
        {1, gvSetReadAddress}, {2, gvResetReadAddress}, {3, gvSetClipOrigin}, {5, gvEnableVAvg},
        {6, gvDisableVAvg}, {7, gvEnableHAvg}, {8, gvDisableHAvg}, {9, gvSetScreenColor},
        {10, gvResetScreenColors}, {13, gvSetScreenColors}, {17, gvAddScreenGroup}, {18, gvRemoveScreenGroup},
        {19, gvSetClipWidth}, {20, gvSetClipHeight}, {29, gvDrawText16}, {31, gvDrawChar}, {33, gvDrawTo},
        {35, gvFillRect}, {36, gvSetCurrentFontCCB}, {37, gvGetCurrentFont}, {38, gvDrawText8},
        {41, gvSetCEControl}, {42, gvSetCEWatchdog}, {45, gvDisplayScreen}, {47, gvSetVDL},
        {50, gvCreateScreenGroup}, {51, gvModifyVDL}, {52, gvSetVBLAttrs}, {53, gvGetVBLAttrs}, {14, gvResetFont},
    };
    rt.register_swi(kGraphicsSwi + 27, "OpenRAMFont", [this](Cpu*) { c.r[0] = uint32_t(kErrNotSupported); });   // the built-in font only
    for (auto [n, vec] : swi_vec) {
        auto f = v.find(vec);
        if (f != v.end()) rt.register_swi(kGraphicsSwi + n, "Graphics SWI " + std::to_string(n), f->second);
    }
    // Fields games read directly from the folio structure.
    const uint32_t g = graphics_base_;
    w32(g + graffolio::VRAMPageSize, 2048);
    w32(g + graffolio::DefaultDisplayWidth, 320);
    w32(g + graffolio::DefaultDisplayHeight, 240);
    w32(g + graffolio::VBLTime, field_us());
    w32(g + graffolio::VBLFreq, rt.cfg.refresh_hz);
    w32(g + graffolio::ZeroPage, alloc(2048, kMemVram));   // all-zero VRAM page (SPORT clears)
    w32(g + graffolio::VIRSPage, alloc(2048, kMemVram));

    auto G = [this](uint32_t n, const char* name, HleFn fn) { rt.register_swi(kGraphicsSwi + n, name, std::move(fn)); };
    G(kDrawCelsSwi, "DrawCels", [this](Cpu*) { c.r[0] = uint32_t(draw_cels_checked(int32_t(arg(0)), arg(1))); });
    G(kDrawScreenCelsSwi, "DrawScreenCels", [this](Cpu*) { c.r[0] = uint32_t(draw_screen_cels_checked(int32_t(arg(0)), arg(1))); });
}

// The audio clock: 240 Hz unless the game sets another rate (SetAudioRate,
// SetAudioDuration), counted from the frame number (60 frames a second, 50 for PAL).
// Crash 'n Burn runs it at 128 Hz and times its music by it; at a fixed
// 240 Hz the music played almost twice too fast.
uint32_t Portfolio::audio_ticks() const {
    const uint64_t elapsed = uint64_t(frame_no_ - audio_rate_frame_) * audio_rate_;   // ticks << 16, times the frame rate
    return audio_rate_ticks_ + uint32_t(elapsed / (uint64_t(rt.cfg.refresh_hz) << 16));
}

void Portfolio::set_audio_rate(uint32_t rate16) {
    rate16 = std::clamp<uint32_t>(rate16, 60u << 16, 1000u << 16);   // the folio's range: 60-1000 Hz
    audio_rate_ticks_ = audio_ticks();
    audio_rate_frame_ = frame_no_;
    audio_rate_ = rate16;
}

uint32_t Portfolio::cue_signal(int32_t cue) {
    auto it = cue_signals_.find(cue);
    if (it != cue_signals_.end()) return it->second;
    // Only with TDORT_OLD_CUE_ALLOC (a cue now gets its signal when made, the
    // lowest free bit, as on the console): taken from the top of the free
    // signals, for games that reserve low bits with AllocSignal(mask) after
    // creating their cues (Real Pinball's music player asks for 0x700 after
    // making four cues).
    uint32_t sig = 0;
    for (uint32_t b = 30; b >= kSigFirstUser; --b)
        if (!(cur().allocated & (1u << b))) { sig = 1u << b; break; }
    cur().allocated |= sig;
    w32(cur().addr + task::AllocatedSigs, cur().allocated);
    cue_signals_[cue] = sig;
    if (sig) cue_signal_task_[cue] = cur().item;
    return sig;
}

void Portfolio::audio_sleep_until(uint32_t ticks) {
    c.r[0] = 0;
    const uint32_t now = audio_ticks();
    if (std::getenv("TDORT_SLEEP_TRACE")) rt.log("sleep-until %u now %u (%+d)", ticks, now, int32_t(ticks - now));
    // A time already past still waits: the folio posts the cue and it fires
    // at the next audio-timer interrupt, so the task yields meanwhile.
    // (Super Street Fighter II Turbo's music thread, the highest priority,
    // sleeps until a fixed time in a loop; returning at once starved the game.)
    // Here the audio clock moves once per frame (4 of its ticks at 240 Hz), so
    // a task may pass a time already gone up to 4 times in a frame, as it
    // would wait for 4 timer interrupts; after that it waits for the next
    // frame. (Slam 'n Jam's music thread catches up this way.)
    if (int32_t(ticks - now) <= 0) {
        if (multitasking() && !std::getenv("TDORT_OLD_SLEEP")) {
            HleTask& t = cur();
            if (t.past_sleep_frame != frame_no_) { t.past_sleep_frame = frame_no_; t.past_sleeps = 0; }
            const uint32_t per_frame = std::max<uint32_t>(1, uint32_t((uint64_t(audio_rate_) + (30u << 16)) / (60u << 16)));
            if (++t.past_sleeps > per_frame) sleep_until(frame_no_ + 1);
        }
        return;
    }
    const uint32_t frames = uint32_t((uint64_t(ticks - now) * (60ull << 16) + audio_rate_ - 1) / audio_rate_);
    if (multitasking()) sleep_until(frame_no_ + frames);
    else rt.request_vblank_wait();
}

void Portfolio::install_other_folios() {
    // Opened by name at start-up; their calls are logged until implemented.
    // Audio folio: no sound output yet, but its clock must run. Games pace
    // music and effects with it (Gex waits on SleepUntilTime at start-up).
    // ~240 ticks per second, derived from the frame counter so it advances
    // even when every task is waiting.
    std::map<int32_t, HleFn> av;
    // GetAudioTime(): the clock moves on during the frame too (the console's
    // audio timer ticks 240 times a second, not at the vertical blank). Mazer
    // paces its game by polling it; read only at frame starts, each of its
    // 70 ms frames waited for a fifth vertical blank and its demo ran at 11.8
    // pictures a second where the console runs 14 (and ended 4 s late).
    // TDORT_OLD_AUDIO_TIME=1: the clock moves once a frame.
    av[-42] = [this](Cpu*) {                                                     // GetAudioTime()
        static const bool old_time = std::getenv("TDORT_OLD_AUDIO_TIME") != nullptr;
        if (old_time) { c.r[0] = audio_ticks(); return; }
        const uint64_t fc = std::max<uint64_t>(1, rt.frame_cycles);
        const uint64_t in_frame = c.cycles > rt.frame_start_cycles ? std::min(c.cycles - rt.frame_start_cycles, fc - 1) : 0;
        const uint64_t elapsed = (uint64_t(frame_no_ - audio_rate_frame_) * fc + in_frame) * audio_rate_;
        c.r[0] = audio_rate_ticks_ + uint32_t(elapsed / (fc * (uint64_t(rt.cfg.refresh_hz) << 16)));
    };
    av[-15] = [this](Cpu*) { c.r[0] = audio_rate_; };                            // GetAudioRate() (16.16 Hz)
    av[-16] = [this](Cpu*) { c.r[0] = uint32_t(((44100ull << 16) + audio_rate_ / 2) / audio_rate_); };   // GetAudioDuration(): sample frames per tick
    // OwnAudioClock() returns an item (the owner key for SetAudioRate and
    // DisownAudioClock); 0 reads as failure: Wing Commander III printed
    // "Clock failed." and stopped at frame 130.
    av[-19] = [this](Cpu*) {
        if (!audio_clock_owner_ || !item(audio_clock_owner_)) audio_clock_owner_ = audio_new(8 /*kAuTuning: a plain audio item*/, "AudioClock");
        c.r[0] = uint32_t(audio_clock_owner_);
    };
    av[-20] = [this](Cpu*) { c.r[0] = 0; };                                      // DisownAudioClock()
    av[-18] = [this](Cpu*) { c.r[0] = cue_signal(int32_t(arg(0))); };            // GetCueSignal(cue)
    // SleepUntilTime(cue, time) is SignalAtTime then a wait: a cue the caller
    // may not post returns SignalAtTime's error at once (see there).
    av[-17] = [this](Cpu*) {
        if (!old_audio_rules()) {
            const int32_t cue = int32_t(arg(0));
            if (!audio_item(cue, kAuCue)) { refused("SleepUntilTime", "not a cue"); c.r[0] = uint32_t(kErrAudioBadItem); return; }
            auto o = cue_owner_.find(cue);
            if (o != cue_owner_.end() && o->second != cur().item) { refused("SleepUntilTime", "cue owned by another task"); c.r[0] = uint32_t(kErrAudioNotOwner); return; }
        }
        audio_sleep_until(arg(1));
    };
    av[-5]  = [this](Cpu*) { audio_sleep_until(audio_ticks() + arg(0)); };       // SleepAudioTicks(ticks)
    install_audio(av);
    make_folio("audio", kSubsysAudio, 128, av);
    // Operamath vectors: 16.16 fixed-point arithmetic (Real Pinball's table
    // physics). Division by zero saturates, as the hardware routine does.
    std::map<int32_t, HleFn> mv;
    auto udiv = [](uint32_t a, uint32_t b, uint32_t* rem) -> uint32_t {
        if (!b) { if (rem) *rem = 0; return 0xFFFFFFFFu; }
        const uint64_t n = uint64_t(a) << 16;
        if (rem) *rem = uint32_t(n % b);
        const uint64_t q = n / b;
        return q > 0xFFFFFFFFull ? 0xFFFFFFFFu : uint32_t(q);
    };
    // Operamath as measured on the console (tools/reference/dspprobe/
    // mathprobe.c: 100 cases of each routine run by the reference emulator's
    // BIOS). Its 16.16 multiplies round toward zero (a negative product came
    // out 1 lower here in half the cases; see mul_f16), a signed divide that
    // overflows gives 0x7FFFFFFF whatever its sign, and AbsVec3_F16 keeps 32
    // bits of the sum of squares (wrapping for long vectors) before its root.
    // PO'ed calls MulSF16 100,000 times a minute; with results 1 off its
    // recorded demo walked off its path. TDORT_OLD_OPERAMATH=1: as before.
    static const bool old_math = std::getenv("TDORT_OLD_OPERAMATH") != nullptr;
    auto sdiv = [](int32_t a, int32_t b, int32_t* rem) -> int32_t {
        if (!b) { if (rem) *rem = 0; return a < 0 ? INT32_MIN : INT32_MAX; }
        const int64_t n = int64_t(a) * 65536;
        if (rem) *rem = int32_t(n % b);
        const int64_t q = n / b;
        if (!old_math && (q > INT32_MAX || q < INT32_MIN)) return INT32_MAX;
        return int32_t(std::clamp<int64_t>(q, INT32_MIN, INT32_MAX));
    };
    mv[-1] = [this](Cpu*) { c.r[0] = uint32_t((uint64_t(arg(0)) * arg(1)) >> 16); };                        // MulUF16
    mv[-2] = [this](Cpu*) { c.r[0] = uint32_t(mul_f16(int64_t(int32_t(arg(0))) * int32_t(arg(1)))); };       // MulSF16
    mv[-3] = [this, udiv](Cpu*) { c.r[0] = udiv(arg(0), arg(1), nullptr); };                                 // DivUF16(d1, d2)
    // The remainder pointer is read before r0 takes the quotient: reading it
    // afterwards stored the remainder at the quotient's address, which in
    // Shadow: War of Succession wrote over its own code every frame.
    // The remainder is also returned in r1, as the OS routine does.
    mv[-4] = [this, udiv](Cpu*) {                                                                            // DivRemUF16(*rem, d1, d2)
        const uint32_t p = arg(0);
        uint32_t rem = 0; c.r[0] = udiv(arg(1), arg(2), &rem); c.r[1] = rem; if (p) w32(p, rem);
    };
    mv[-5] = [this, sdiv](Cpu*) { c.r[0] = uint32_t(sdiv(int32_t(arg(0)), int32_t(arg(1)), nullptr)); };    // DivSF16(d1, d2)
    mv[-6] = [this, sdiv](Cpu*) {                                                                            // DivRemSF16(*rem, d1, d2)
        const uint32_t p = arg(0);
        int32_t rem = 0; c.r[0] = uint32_t(sdiv(int32_t(arg(1)), int32_t(arg(2)), &rem)); c.r[1] = uint32_t(rem); if (p) w32(p, uint32_t(rem));
    };
    mv[-7] = [this, udiv](Cpu*) { c.r[0] = udiv(0x10000u, arg(0), nullptr); };                               // RecipUF16
    mv[-8] = [this, sdiv](Cpu*) { c.r[0] = uint32_t(sdiv(0x10000, int32_t(arg(0)), nullptr)); };            // RecipSF16
    make_folio("Operamath", kSubsysMath, 64, mv);
    install_math_swis();
    install_international();
    install_compression();
    install_jstring();

    // Audio SWIs, named so the log reads as an implementation checklist.
    static const std::pair<uint32_t, const char*> audio[] = {
        {0, "TweakKnob"}, {1, "StartInstrument"}, {2, "ReleaseInstrument"}, {3, "StopInstrument"},
        {4, "TuneInsTemplate"}, {5, "TuneInstrument"}, {8, "ConnectInstruments"}, {9, "TraceAudio"},
        {10, "AllocAmplitude"}, {11, "FreeAmplitude"}, {12, "DisconnectInstruments"}, {13, "SignalAtTime"},
        {15, "SetAudioRate"}, {16, "SetAudioDuration"}, {17, "TweakRawKnob"}, {18, "StartAttachment"},
        {19, "ReleaseAttachment"}, {20, "StopAttachment"}, {21, "LinkAttachments"}, {22, "MonitorAttachment"},
        {23, "SetMasterTuning"}, {24, "AbandonInstrument"}, {25, "AdoptInstrument"}, {26, "ScavengeInstrument"},
        {27, "SetAudioItemInfo"}, {28, "PauseInstrument"}, {29, "ResumeInstrument"}, {30, "WhereAttachment"},
        {32, "BendInstrumentPitch"}, {33, "AbortTimerCue"}, {34, "EnableAudioInput"}, {36, "ReadProbe"},
        {38, "GetAudioFrameCount"}, {39, "GetAudioCyclesUsed"},
    };
    for (auto& [n, name] : audio) {
        std::string nm = std::string("audio:") + name;
        rt.register_swi(kAudioSwi + n, nm, [this, nm](Cpu*) { stub(nm); }, true);
    }
    install_audio_swis();
    // SignalAtTime(cue, time): raise the cue's signal when the clock gets there.
    // As in the folio (swiSignalAtTime, swiAbortTimerCue): the cue must be a
    // cue the caller owns (AF_ERR_BADITEM, AF_ERR_NOTOWNER), and a cue already
    // waiting for its time cannot be posted again (AF_ERR_INUSE; the first
    // time stands). Here any number got a signal bit made up for it, and a
    // second post signalled twice. TDORT_OLD_AUDIO_RULES=1: as before.
    auto cue_refused = [this](const char* call, int32_t cue) {
        if (old_audio_rules()) return false;
        HleItem* q = audio_item(cue, kAuCue);
        if (!q) { refused(call, "not a cue"); c.r[0] = uint32_t(kErrAudioBadItem); return true; }
        auto o = cue_owner_.find(cue);
        if (o != cue_owner_.end() && o->second != cur().item) { refused(call, "cue owned by another task"); c.r[0] = uint32_t(kErrAudioNotOwner); return true; }
        return false;
    };
    rt.register_swi(kAudioSwi + 13, "audio:SignalAtTime", [this, cue_refused](Cpu*) {
        const int32_t cue = int32_t(arg(0));
        if (cue_refused("SignalAtTime", cue)) return;
        const uint32_t mask = cue_signal(cue);
        if (!old_audio_rules())
            for (const TimedSignal& t : timed_signals_)
                if (t.task == cur().item && t.mask == mask) { refused("SignalAtTime", "cue already waiting"); c.r[0] = uint32_t(kErrAudioInUse); return; }
        timed_signals_.push_back({cur().item, mask, arg(1)});
        c.r[0] = 0;
    });
    rt.register_swi(kAudioSwi + 33, "audio:AbortTimerCue", [this, cue_refused](Cpu*) {
        if (cue_refused("AbortTimerCue", int32_t(arg(0)))) return;
        const uint32_t mask = cue_signal(int32_t(arg(0)));
        timed_signals_.erase(std::remove_if(timed_signals_.begin(), timed_signals_.end(),
                                            [&](const TimedSignal& t) { return t.mask == mask; }), timed_signals_.end());
        c.r[0] = 0;
    });
}

// ============================================================================
// Math folio SWIs (operamath.h, MATHSWI = 0x50000): vector and matrix work in
// 16.16 fixed point. Vectors are rows multiplied on the left of row-major
// matrices: dest[i] = sum over j of v[j] * m[j][i]. Products are summed at 32.32
// and shifted once. Escape from Monster Manor builds its 3D view with these;
// without them every wall column came out at the same wrong place.
// ============================================================================
void Portfolio::install_math_swis() {
    auto rd = [this](uint32_t a) { return int32_t(r32(a)); };
    auto wr = [this](uint32_t a, int64_t v) { w32(a, uint32_t(int32_t(v))); };
    // vec (n) x mat (n x n) -> dest; dest may alias vec
    auto vecmat = [this, rd, wr](uint32_t dest, uint32_t vec, uint32_t mat, int n) {
        int64_t out[4] = {};
        for (int i = 0; i < n; ++i) {
            int64_t sum = 0;
            for (int j = 0; j < n; ++j) sum += int64_t(rd(vec + 4u * j)) * rd(mat + 4u * uint32_t(j * n + i));
            out[i] = sum >> 16;
        }
        for (int i = 0; i < n; ++i) wr(dest + 4u * i, out[i]);
    };
    auto matmat = [this, rd, wr](uint32_t dest, uint32_t a, uint32_t b, int n) {
        int64_t out[16] = {};
        for (int i = 0; i < n; ++i)
            for (int k = 0; k < n; ++k) {
                int64_t sum = 0;
                for (int j = 0; j < n; ++j) sum += int64_t(rd(a + 4u * uint32_t(i * n + j))) * rd(b + 4u * uint32_t(j * n + k));
                out[i * n + k] = sum >> 16;
            }
        for (int i = 0; i < n * n; ++i) wr(dest + 4u * uint32_t(i), out[i]);
    };
    auto divz = [this, rd, wr, vecmat](uint32_t dest, uint32_t vec, uint32_t mat, int32_t nn) {
        vecmat(dest, vec, mat, 3);
        const int64_t z = rd(dest + 8);
        if (z != 0) {
            wr(dest + 0, int64_t(rd(dest + 0)) * nn / z);
            wr(dest + 4, int64_t(rd(dest + 4)) * nn / z);
        }
    };
    auto stack_arg = [this](int k) { return r32(c.r[13] + 4u * uint32_t(k)); };   // 5th argument onwards
    // The console runs these as ARM routines that feed MADAM's matrix unit
    // (which answers at once) a vector at a time: about 48 CPU clocks per
    // 3-element vector (load, store to the unit, poll, read back, store) and
    // 56 per 4-element one, plus about 250 for the setup, the matrix and the
    // math semaphore. Counted for free here, Alone in the Dark's 3D ran at
    // 60 frames a second where the console runs at 30.
    // TDORT_OLD_MATH_TIMING=1: free again.
    auto charge = [this](uint64_t fixed, uint64_t per, uint64_t count) {
        static const bool old = std::getenv("TDORT_OLD_MATH_TIMING") != nullptr;
        if (c.real_timing && !old) c.cycles += fixed + per * count;
    };
    auto M = [this](uint32_t n, const char* name, HleFn fn) { rt.register_swi(kMathSwi + n, name, std::move(fn)); };
    using std::sqrt;

    M(0, "MulVec3Mat33_F16", [this, vecmat, charge](Cpu*) { vecmat(arg(0), arg(1), arg(2), 3); charge(250, 48, 1); });
    M(1, "MulMat33Mat33_F16", [this, matmat, charge](Cpu*) { matmat(arg(0), arg(1), arg(2), 3); charge(250, 48, 3); });
    M(2, "MulManyVec3Mat33_F16", [this, vecmat, charge](Cpu*) {
        for (uint32_t k = 0, n = arg(3); k < n && k < 100000; ++k) vecmat(arg(0) + 12 * k, arg(1) + 12 * k, arg(2), 3);
        charge(250, 48, std::min<uint32_t>(arg(3), 100000));
    });
    // objectlist[i] -> object; ObjOffset1: offsets of the dest-array pointer,
    // the source-array pointer, the matrix and the count inside the object.
    auto obj_vec = [this, vecmat, charge](uint32_t list, uint32_t off, uint32_t count, int n) {
        const uint32_t od = r32(off), os = r32(off + 4), om = r32(off + 8), oc = r32(off + 12);
        for (uint32_t i = 0; i < count && i < 100000; ++i) {
            const uint32_t o = r32(list + 4 * i);
            if (!o) continue;
            const uint32_t d = r32(o + od), sv = r32(o + os), cnt = r32(o + oc);
            for (uint32_t k = 0; k < cnt && k < 100000; ++k)
                vecmat(d + uint32_t(4 * n) * k, sv + uint32_t(4 * n) * k, o + om, n);
            charge(250, n == 4 ? 56 : 48, std::min<uint32_t>(cnt, 100000));   // a matrix load per object
        }
    };
    // ObjOffset2: offsets of the destination and source matrices in the object.
    auto obj_mat = [this, matmat](uint32_t list, uint32_t off, uint32_t mat, uint32_t count, int n) {
        const uint32_t od = r32(off), os = r32(off + 4);
        for (uint32_t i = 0; i < count && i < 100000; ++i) {
            const uint32_t o = r32(list + 4 * i);
            if (o) matmat(o + od, o + os, mat, n);
        }
    };
    M(3, "MulObjectVec3Mat33_F16", [this, obj_vec](Cpu*) { obj_vec(arg(0), arg(1), arg(2), 3); });   // charged in obj_vec
    M(4, "MulObjectMat33_F16", [this, obj_mat, charge](Cpu*) { obj_mat(arg(0), arg(1), arg(2), arg(3), 3); charge(250, 3 * 48 + 40, std::min<uint32_t>(arg(3), 100000)); });
    // 16.16 multiplies in software (the ARM60 has no 64-bit multiply): about
    // 30 clocks an element; dot and cross products a few of those.
    M(5, "MulManyF16", [this, rd, wr, charge](Cpu*) {
        for (uint32_t k = 0, n = arg(3); k < n && k < 1000000; ++k)
            wr(arg(0) + 4 * k, mul_f16(int64_t(rd(arg(1) + 4 * k)) * rd(arg(2) + 4 * k)));
        charge(40, 30, std::min<uint32_t>(arg(3), 1000000));
    });
    M(6, "MulScalarF16", [this, rd, wr, charge](Cpu*) {
        const int64_t sc = int32_t(arg(2));
        charge(40, 30, std::min<uint32_t>(arg(3), 1000000));
        for (uint32_t k = 0, n = arg(3); k < n && k < 1000000; ++k) wr(arg(0) + 4 * k, mul_f16(int64_t(rd(arg(1) + 4 * k)) * sc));
    });
    M(7, "MulVec4Mat44_F16", [this, vecmat, charge](Cpu*) { vecmat(arg(0), arg(1), arg(2), 4); charge(300, 56, 1); });
    M(8, "MulMat44Mat44_F16", [this, matmat, charge](Cpu*) { matmat(arg(0), arg(1), arg(2), 4); charge(300, 56, 4); });
    M(9, "MulManyVec4Mat44_F16", [this, vecmat, charge](Cpu*) {
        for (uint32_t k = 0, n = arg(3); k < n && k < 100000; ++k) vecmat(arg(0) + 16 * k, arg(1) + 16 * k, arg(2), 4);
        charge(300, 56, std::min<uint32_t>(arg(3), 100000));
    });
    M(10, "MulObjectVec4Mat44_F16", [this, obj_vec](Cpu*) { obj_vec(arg(0), arg(1), arg(2), 4); });
    M(11, "MulObjectMat44_F16", [this, obj_mat, charge](Cpu*) { obj_mat(arg(0), arg(1), arg(2), arg(3), 4); charge(300, 4 * 56 + 40, std::min<uint32_t>(arg(3), 100000)); });
    M(12, "Dot3_F16", [this, rd, charge](Cpu*) {
        charge(40, 30, 3);
        int64_t s = 0; for (int j = 0; j < 3; ++j) s += int64_t(rd(arg(0) + 4u * j)) * rd(arg(1) + 4u * j);
        c.r[0] = uint32_t(int32_t(s >> 16));
    });
    M(13, "Dot4_F16", [this, rd, charge](Cpu*) {
        charge(40, 30, 4);
        int64_t s = 0; for (int j = 0; j < 4; ++j) s += int64_t(rd(arg(0) + 4u * j)) * rd(arg(1) + 4u * j);
        c.r[0] = uint32_t(int32_t(s >> 16));
    });
    M(14, "Cross3_F16", [this, rd, wr, charge](Cpu*) {
        charge(40, 30, 6);
        const int64_t a0 = rd(arg(1)), a1 = rd(arg(1) + 4), a2 = rd(arg(1) + 8);
        const int64_t b0 = rd(arg(2)), b1 = rd(arg(2) + 4), b2 = rd(arg(2) + 8);
        wr(arg(0), (a1 * b2 - a2 * b1) >> 16); wr(arg(0) + 4, (a2 * b0 - a0 * b2) >> 16); wr(arg(0) + 8, (a0 * b1 - a1 * b0) >> 16);
    });
    auto absvec = [this, rd](uint32_t v, int n) {
        double s = 0; for (int j = 0; j < n; ++j) { const double x = rd(v + 4u * j) / 65536.0; s += x * x; }
        return uint32_t(std::min(sqrt(s) * 65536.0, 4294967295.0));
    };
    M(15, "AbsVec3_F16", [this, absvec, rd, charge](Cpu*) {   // and a square root
        static const bool old_abs = std::getenv("TDORT_OLD_OPERAMATH") != nullptr;
        if (old_abs) c.r[0] = absvec(arg(0), 3);
        else {      // as measured: 32 bits of the 16.16 sum of squares, then its root
            int64_t sq = 0;
            for (int j = 0; j < 3; ++j) { const int64_t x = rd(arg(0) + 4u * j); sq += x * x; }
            const uint64_t v = uint64_t(uint32_t(uint64_t(sq) >> 16)) << 16;
            uint64_t r = uint64_t(std::sqrt(double(v)));
            while (r * r > v) --r;
            while ((r + 1) * (r + 1) <= v) ++r;
            c.r[0] = uint32_t(r);
        }
        charge(300, 30, 3);
    });
    M(16, "AbsVec4_F16", [this, absvec, charge](Cpu*) { c.r[0] = absvec(arg(0), 4); charge(300, 30, 4); });
    M(17, "MulVec3Mat33DivZ_F16", [this, divz, charge](Cpu*) { divz(arg(0), arg(1), arg(2), int32_t(arg(3))); charge(250, 48, 1); });
    M(18, "MulManyVec3Mat33DivZ_F16", [this, divz, charge](Cpu*) {    // (mmv3m33d*): dest, src, mat, n, count
        const uint32_t s = arg(0);
        const uint32_t d = r32(s), sv = r32(s + 4), m = r32(s + 8), cnt = r32(s + 16);
        const int32_t nn = int32_t(r32(s + 12));
        for (uint32_t k = 0; k < cnt && k < 100000; ++k) divz(d + 12 * k, sv + 12 * k, m, nn);
        charge(250, 48, std::min<uint32_t>(cnt, 100000));
    });
    (void)stack_arg;
}

} // namespace tdort
