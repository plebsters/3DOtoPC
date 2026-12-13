// hd_textures.cpp - HD texture packs (see hd_textures.h).
#include "hd_textures.h"
#include "png_write.h"
#include <cctype>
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
    if (fs::is_directory(tex, ec))
        for (auto& e : fs::directory_iterator(tex, ec)) {
            uint64_t k;
            std::string ext = e.path().extension().u8string();
            for (char& c : ext) c = char(std::tolower(static_cast<unsigned char>(c)));
            if (ext == ".png" && parse_key(e.path().stem().u8string(), k)) pack_.insert(k);
        }
}

const HdTex* HdTextures::find(uint64_t key) {
    if (!enabled || !pack_.count(key)) return nullptr;
    auto it = loaded_.find(key);
    if (it != loaded_.end()) return it->second.get();
    std::unique_ptr<HdTex> t;
    std::ifstream f(fs::u8path(dir_ + hd_key_name(key) + ".png"), std::ios::binary);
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
        if (!bilinear) { t->argb.clear(); t->argb.shrink_to_fit(); }
        stbi_image_free(px);
    }
    const HdTex* r = t.get();
    loaded_[key] = std::move(t);          // a file that won't load stays null: not read again
    return r;
}

bool HdTextures::want_dump(uint64_t key) {
    return dump_ && seen_.insert(key).second;
}

void HdTextures::dump(uint64_t key, const std::vector<uint32_t>& argb, int w, int h) {
    if (w <= 0 || h <= 0) return;
    const std::vector<uint8_t> png = png_encode(argb.data(), w, h, true);
    std::ofstream f(fs::u8path(dir_ + "dump" + std::string(1, char(fs::path::preferred_separator)) + hd_key_name(key) + ".png"),
                    std::ios::binary);
    if (f.write(reinterpret_cast<const char*>(png.data()), std::streamsize(png.size()))) ++dumped_count_;
}

} // namespace tdort
