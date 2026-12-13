// hd_textures.h - HD texture packs: pictures that replace a game's cel art
// when it is drawn at the F12 detail level (2x-4x).
//
// Every cel picture is known by a fingerprint of what the cel engine reads
// to draw it: its pixel data, its format (bits a pixel, packed or not, size)
// and, for coded pixels, its colour table (PLUT), since games recolour the
// same picture. In the game's folder:
//   textures\<fingerprint>.png        a replacement (any size; transparency kept)
//   textures\dump\<fingerprint>.png   dump mode: each picture the game draws, as the
//                                     console sees it, once (made when the folder
//                                     textures\dump exists, or TDORT_DUMP_TEXTURES=1)
// A replacement is drawn where the cel's own pixels would be: each finer pixel
// takes its colour from the replacement at the same place in the picture, and
// the 3DO's blending (translucency, shading) still applies on top. At 1x the
// game draws as on the console. Nothing is fetched: packs are files you add.
// Sampling takes the nearest texel (a replacement 4x the cel's size at Detail
// 4x is about one texel a pixel); TDORT_HD_BILINEAR=1 blends four.
#pragma once
#include <cstdint>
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
};

class HdTextures {
public:
    // The game's folder (the one holding data\). Finds the pack and whether to dump.
    void set_folder(const std::string& game_dir);
    bool has_pack() const { return !pack_.empty(); }
    bool dumping() const { return dump_; }
    bool enabled = true;                  // the pause menu's "HD textures" (A/B comparing)
    // The replacement for a fingerprint, loaded the first time; null if the pack has none.
    const HdTex* find(uint64_t key);
    // Dump mode: true the first time a fingerprint is seen (and it isn't on disk yet).
    bool want_dump(uint64_t key);
    void dump(uint64_t key, const std::vector<uint32_t>& argb, int w, int h);
    size_t dumped() const { return dumped_count_; }
    size_t loaded() const { return loaded_.size(); }

private:
    std::string dir_;                     // textures folder, with a trailing separator
    bool dump_ = false;
    std::unordered_set<uint64_t> pack_;   // fingerprints with a replacement file
    std::unordered_map<uint64_t, std::unique_ptr<HdTex>> loaded_;
    std::unordered_set<uint64_t> seen_;   // dump mode: done (dumped, or already on disk)
    size_t dumped_count_ = 0;
};

std::string hd_key_name(uint64_t key);    // 16 hex digits

} // namespace tdort
