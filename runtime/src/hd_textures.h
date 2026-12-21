// hd_textures.h - HD texture packs: pictures that replace a game's cel art
// when it is drawn at the F12 detail level (2x-4x).
//
// Every cel picture is known by a fingerprint of its pixel data and format
// (tdort/cel_image.h): the same picture drawn darker or tinted by another
// colour table keeps its name and the replacement is shaded to match; drawn
// in other colours altogether it is another picture (its name includes them).
// In the game's folder:
//   textures\<fingerprint>.png        a replacement (any size; transparency kept)
//   textures\<fingerprint>.plut       the colours it was made from (from the dump)
//   textures\dump\<fingerprint>.png   dump mode: each picture the game draws, as the
//                                     console sees it, once (made when the folder
//                                     textures\dump exists, or TDORT_DUMP_TEXTURES=1;
//                                     the converter's "textures" command also puts
//                                     the pictures from the disc's files there)
// A replacement is drawn where the cel's own pixels would be: each finer pixel
// takes its colour from the replacement at the same place in the picture, and
// the 3DO's blending (translucency, shading) still applies on top. At 1x the
// game draws as on the console. Nothing is fetched: packs are files you add.
// Sampling takes the nearest texel (a replacement 4x the cel's size at Detail
// 4x is about one texel a pixel); TDORT_HD_BILINEAR=1 blends four.
#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <thread>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace tdort {

struct HdTex {
    int w = 0, h = 0;
    std::vector<uint32_t> argb;           // 0xAARRGGBB, w x h (kept only with TDORT_HD_BILINEAR)
    bool opaque = true;                   // no pixel less than fully opaque (the faster path)
    std::vector<uint16_t> c555;           // the same as 3DO pixels; 0xFFFF where transparent (nearest sampling)
    std::vector<uint16_t> ref;            // the colours it was made from (<key>.plut); empty: none known
    int src_w = 0, src_h = 0;             // the picture's own size in pixels (<key>.rows), 0: not known
    // Mipmaps: the picture halved again and again (mips[0] is half size, down to 1x1),
    // each texel the average of the opaque ones under it. A cel drawn small (a far wall)
    // samples the copy with about one texel per finer pixel; sampling the full picture
    // there skipped most of its texels and the wall sparkled as it moved.
    // TDORT_OLD_HD_MIPMAPS=1: none.
    struct Level { int w = 0, h = 0; std::vector<uint16_t> c555; std::vector<uint32_t> argb; };
    bool smooth = false;                  // sampled bilinear whatever TDORT_HD_BILINEAR says (a video cel's own picture)
    std::vector<Level> mips;
};

class HdTextures {
public:
    ~HdTextures();
    // Pictures being saved are compressed and written on a thread of their own;
    // this waits until every one handed over is on disk (before the totals are logged).
    void flush();
    // The game's folder (the one holding data\). Finds the pack and whether to dump.
    void set_folder(const std::string& game_dir);
    bool has_pack() const { return !pack_.empty(); }
    bool dumping() const { return dump_; }
    bool enabled = true;                  // the pause menu's "HD textures" (A/B comparing)
    // The replacement for a fingerprint, loaded the first time; null if the pack has none.
    const HdTex* find(uint64_t key);
    // Dump mode: true the first time a fingerprint is seen (and it isn't on disk yet).
    bool want_dump(uint64_t key);
    // ...and the picture with the colours it was drawn with (n of them, 0: uncoded).
    void dump(uint64_t key, const std::vector<uint32_t>& argb, int w, int h, const uint16_t* colours, int n);
    // The colours a dumped picture was saved with (dump\<key>.plut); null if none.
    const std::vector<uint16_t>* dumped_colours(uint64_t key);
    // A picture some of whose rows these are (rows[0..n) are row_keys of what is
    // drawn): its fingerprint and the first row's number in it; from the pack
    // (pack = true) or from the dump. False if none.
    bool find_rows(const std::vector<uint64_t>& rows, bool pack, uint64_t& key, int& first_row);
    bool has_rows(bool pack) const { return pack ? !pack_rows_.empty() : !dump_rows_.empty(); }
    // Dump mode: the picture's rows and size, saved as <key>.rows beside it.
    void dump_rows(uint64_t key, const std::vector<uint64_t>& rows, int w, int h);
    size_t dumped() const { return dumped_count_; }
    size_t loaded() const { return loaded_.size(); }
    // Cels drawn at 2x-4x with and without a replacement (the log's summary).
    uint64_t drawn_hd = 0, drawn_plain = 0;
    // Pictures (16x16 and up) drawn without a replacement while a pack was on, how often:
    // written to textures/missing.txt at the end (most drawn first) for the launcher.
    void note_missing(uint64_t key, int w, int h);
    void write_missing() const;

    // Video (a cel whose picture changes at the same place frame after frame: Killing
    // Time's actors). Kept apart from the pictures, in their own folders:
    //   textures\video\<fingerprint>.png        an upscaled frame
    //   textures\video\dump\<fingerprint>.png   collecting: each frame as the game drew it
    // screen = true: whole screens of a film the game writes itself with no cels
    // (Killing Time's intro), in textures\video\screen and textures\video\screen\dump.
    // A frame with an upscaled version is drawn from it at 2x-4x; one without is drawn
    // as before. Only the last few dozen are kept loaded (a film has thousands).
    bool want_video_dump(uint64_t key, bool screen = false);
    void video_dump(uint64_t key, const std::vector<uint32_t>& argb, int w, int h, bool screen = false);
    std::shared_ptr<const HdTex> find_video(uint64_t key, bool screen = false);
    bool has_video_pack(bool screen = false) const { return !video_pack_[screen].empty(); }
    std::atomic<uint64_t> video_dumped{0}, screen_dumped{0};
    uint64_t video_hd = 0, video_plain = 0;
    uint64_t screen_hd = 0, screen_plain = 0;

private:
    struct Missing { int w = 0, h = 0; uint64_t count = 0; };
    std::unordered_map<uint64_t, Missing> missing_;
    std::string dir_;                     // textures folder, with a trailing separator
    bool dump_ = false;
    bool video_dump_on_ = false;          // video frames collected too (textures\video\dump exists)
    std::unordered_set<uint64_t> pack_;   // fingerprints with a replacement file
    std::unordered_map<uint64_t, std::unique_ptr<HdTex>> loaded_;
    std::unordered_set<uint64_t> seen_;   // dump mode: done (dumped, or already on disk)
    std::unordered_map<uint64_t, std::vector<uint16_t>> dumped_colours_;
    struct Rows { std::vector<uint64_t> keys; int w = 0, h = 0; };
    std::unordered_map<uint64_t, Rows> pack_rows_, dump_rows_;          // picture -> its rows
    std::unordered_multimap<uint64_t, std::pair<uint64_t, int>> pack_row_at_, dump_row_at_;   // row -> (picture, row number)
    void index_rows(const std::string& folder, bool pack);
    std::atomic<size_t> dumped_count_{0};
    // The writer: PNGs to save, in order (kind 0: a picture, 1: a video frame, 2: a screen).
    // kind 3: a small text file (a picture's .plut or .rows), written as is.
    struct SaveJob { std::string path; std::vector<uint32_t> argb; int w = 0, h = 0, kind = 0; std::string text; };
    void save_png(std::string path, const std::vector<uint32_t>& argb, int w, int h, int kind);
    void save_text(std::string path, std::string text);
    bool save_queue_full();
    void writer_loop();
    std::vector<std::thread> more_writers_;
    std::mutex save_m_;
    std::condition_variable save_cv_, save_done_;
    std::deque<SaveJob> save_q_;
    int save_busy_ = 0;
    bool save_quit_ = false;
    std::thread writer_;
    // [0] cels, [1] whole screens
    std::unordered_set<uint64_t> video_pack_[2], video_seen_[2];
    std::unordered_map<uint64_t, std::shared_ptr<const HdTex>> video_loaded_[2];
    std::vector<uint64_t> video_order_[2];   // loaded frames, oldest first
    bool video_dir_made_[2] = {false, false};
};

std::string hd_key_name(uint64_t key);    // 16 hex digits

} // namespace tdort
