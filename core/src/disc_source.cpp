// disc_source.cpp - unpacking discs packed in a CHD, ZIP, 7z or RAR file.
// See disc_source.h. Libraries (third_party/): libchdr (CHD), miniz (ZIP),
// the LZMA SDK's 7z decoder, and UnRAR. All read files only; nothing here
// touches the network.
#include "disc_source.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <memory>
#include <random>
#include <vector>

#include <libchdr/chd.h>      // these C headers declare C linkage themselves
extern "C" {
#include <libchdr/cdrom.h>
}
#include "7z.h"
#include "7zCrc.h"
#include "miniz.h"

namespace fs = std::filesystem;

namespace tdo {
// disc_source_rar.cpp (UnRAR's headers are kept out of this file)
bool unpack_rar(const fs::path& src, const fs::path& dir, std::string& err);
namespace {

std::string lower_ext(const fs::path& p) {
    std::string e = p.extension().u8string();
    for (auto& c : e) c = char(std::tolower(static_cast<unsigned char>(c)));
    return e;
}

// fopen that takes any path (wide names on Windows), and 64-bit seeks.
std::FILE* open_file(const fs::path& p, bool write) {
#ifdef _WIN32
    return _wfopen(p.c_str(), write ? L"wb" : L"rb");
#else
    return std::fopen(p.c_str(), write ? "wb" : "rb");
#endif
}
int seek64(std::FILE* f, int64_t off, int whence) {
#ifdef _WIN32
    return _fseeki64(f, off, whence);
#else
    return fseeko(f, off_t(off), whence);
#endif
}
int64_t tell64(std::FILE* f) {
#ifdef _WIN32
    return _ftelli64(f);
#else
    return int64_t(ftello(f));
#endif
}

struct FileCloser { void operator()(std::FILE* f) const { if (f) std::fclose(f); } };
using FilePtr = std::unique_ptr<std::FILE, FileCloser>;

// An archive member's name as a path inside `dir`, or empty when it would
// land outside it (absolute names, "..", drive letters).
fs::path safe_member(const fs::path& dir, const fs::path& name) {
    fs::path rel;
    for (const auto& part : name.relative_path()) {
        const auto s = part.u8string();
        if (s.empty() || s == ".") continue;
        if (s == ".." || s.find(':') != std::string::npos) return {};
        rel /= part;
    }
    if (name.has_root_path() || rel.empty()) return {};
    return dir / rel;
}

// ---- CHD --------------------------------------------------------------------

// The first data track of a CD CHD, written as 2048-byte sectors.
bool unpack_chd(const fs::path& src, const fs::path& iso, std::string& err) {
    FilePtr f(open_file(src, false));
    if (!f) { err = "can't open " + src.u8string(); return false; }
    chd_file* chd = nullptr;
    chd_error ce = chd_open_file(f.get(), CHD_OPEN_READ, nullptr, &chd);
    if (ce != CHDERR_NONE) { err = std::string("not a readable CHD file: ") + chd_error_string(ce); return false; }
    std::unique_ptr<chd_file, void (*)(chd_file*)> hold(chd, chd_close);
    const chd_header* h = chd_get_header(chd);
    const uint32_t hunk = h->hunkbytes;
    if (hunk == 0 || hunk % CD_FRAME_SIZE != 0) { err = "this CHD isn't a CD image (hard disk or DVD CHDs aren't 3DO discs)"; return false; }
    const uint32_t frames_per_hunk = hunk / CD_FRAME_SIZE;

    // Walk the tracks: each is stored padded to a multiple of 4 frames.
    uint64_t frame_ofs = 0;
    for (uint32_t i = 0; i < 99; ++i) {
        char meta[512] = {};
        uint32_t len = 0;
        int track = 0, frames = 0, pregap = 0, postgap = 0;
        char type[64] = {}, sub[64] = {}, pgtype[64] = {}, pgsub[64] = {};
        if (chd_get_metadata(chd, CDROM_TRACK_METADATA2_TAG, i, meta, sizeof meta - 1, &len, nullptr, nullptr) == CHDERR_NONE) {
            if (std::sscanf(meta, CDROM_TRACK_METADATA2_FORMAT, &track, type, sub, &frames, &pregap, pgtype, pgsub, &postgap) < 4) break;
        } else if (chd_get_metadata(chd, CDROM_TRACK_METADATA_TAG, i, meta, sizeof meta - 1, &len, nullptr, nullptr) == CHDERR_NONE) {
            if (std::sscanf(meta, CDROM_TRACK_METADATA_FORMAT, &track, type, sub, &frames) < 4) break;
        } else break;
        const uint64_t stored = uint64_t(frames) + ((CD_TRACK_PADDING - frames % CD_TRACK_PADDING) % CD_TRACK_PADDING);
        const std::string t = type;
        if (t == "AUDIO") { frame_ofs += stored; continue; }

        // where the 2048 bytes of user data sit in each 2352-byte frame
        uint32_t data_off;
        if (t == "MODE1" || t == "MODE2_FORM1") data_off = 0;
        else if (t == "MODE1_RAW") data_off = 16;
        else if (t == "MODE2_RAW") data_off = 24;
        else { err = "the CHD's first data track has type " + t + ", which isn't a 3DO disc format"; return false; }
        // a pregap stored in the file ("V" pregap type) comes before the data
        const uint32_t skip = (pgtype[0] == 'V') ? uint32_t(pregap) : 0;
        const uint64_t first = frame_ofs + skip, count = uint64_t(frames) - skip;

        FilePtr out(open_file(iso, true));
        if (!out) { err = "can't write " + iso.u8string(); return false; }
        std::vector<uint8_t> buf(hunk);
        uint32_t loaded = UINT32_MAX;
        for (uint64_t fr = first; fr < first + count; ++fr) {
            const uint32_t hn = uint32_t(fr / frames_per_hunk);
            if (hn != loaded) {
                ce = chd_read(chd, hn, buf.data());
                if (ce != CHDERR_NONE) { err = std::string("reading the CHD failed: ") + chd_error_string(ce); return false; }
                loaded = hn;
            }
            const uint8_t* sec = buf.data() + (fr % frames_per_hunk) * CD_FRAME_SIZE + data_off;
            if (std::fwrite(sec, 1, 2048, out.get()) != 2048) { err = "writing " + iso.u8string() + " failed (disk full?)"; return false; }
        }
        if (std::fflush(out.get()) != 0) { err = "writing " + iso.u8string() + " failed (disk full?)"; return false; }
        return true;
    }
    err = "the CHD has no data track";
    return false;
}

// ---- ZIP --------------------------------------------------------------------

size_t zip_read(void* op, mz_uint64 ofs, void* buf, size_t n) {
    auto* f = static_cast<std::FILE*>(op);
    if (seek64(f, int64_t(ofs), SEEK_SET) != 0) return 0;
    return std::fread(buf, 1, n, f);
}
size_t zip_write(void* op, mz_uint64, const void* buf, size_t n) {
    return std::fwrite(buf, 1, n, static_cast<std::FILE*>(op));
}

bool unpack_zip(const fs::path& src, const fs::path& dir, std::string& err) {
    FilePtr f(open_file(src, false));
    if (!f) { err = "can't open " + src.u8string(); return false; }
    seek64(f.get(), 0, SEEK_END);
    const int64_t size = tell64(f.get());
    mz_zip_archive zip{};
    zip.m_pRead = zip_read;
    zip.m_pIO_opaque = f.get();
    if (!mz_zip_reader_init(&zip, mz_uint64(size), 0)) {
        err = std::string("not a readable ZIP file: ") + mz_zip_get_error_string(mz_zip_get_last_error(&zip));
        return false;
    }
    bool ok = true;
    const mz_uint n = mz_zip_reader_get_num_files(&zip);
    for (mz_uint i = 0; i < n && ok; ++i) {
        mz_zip_archive_file_stat st;
        if (!mz_zip_reader_file_stat(&zip, i, &st) || st.m_is_directory) continue;
        if (!st.m_is_supported) { err = std::string("the ZIP uses a method that can't be read (encrypted?): ") + st.m_filename; ok = false; break; }
        const fs::path dest = safe_member(dir, fs::u8path(st.m_filename));
        if (dest.empty()) continue;
        std::error_code ec;
        fs::create_directories(dest.parent_path(), ec);
        FilePtr out(open_file(dest, true));
        if (!out) { err = "can't write " + dest.u8string(); ok = false; break; }
        if (!mz_zip_reader_extract_to_callback(&zip, i, zip_write, out.get(), 0) || std::fflush(out.get()) != 0) {
            err = std::string("unpacking ") + st.m_filename + " failed: " + mz_zip_get_error_string(mz_zip_get_last_error(&zip));
            ok = false;
        }
    }
    mz_zip_reader_end(&zip);
    return ok;
}

// ---- 7z ---------------------------------------------------------------------

struct SeekFile { ISeekInStream vt; std::FILE* f; };
SRes sz_read(ISeekInStreamPtr p, void* buf, size_t* size) {
    auto* s = Z7_CONTAINER_FROM_VTBL(p, SeekFile, vt);
    *size = std::fread(buf, 1, *size, s->f);
    return std::ferror(s->f) ? SZ_ERROR_READ : SZ_OK;
}
SRes sz_seek(ISeekInStreamPtr p, Int64* pos, ESzSeek origin) {
    auto* s = Z7_CONTAINER_FROM_VTBL(p, SeekFile, vt);
    const int w = origin == SZ_SEEK_SET ? SEEK_SET : origin == SZ_SEEK_CUR ? SEEK_CUR : SEEK_END;
    if (seek64(s->f, *pos, w) != 0) return SZ_ERROR_READ;
    *pos = tell64(s->f);
    return SZ_OK;
}
void* sz_alloc(ISzAllocPtr, size_t n) { return n ? std::malloc(n) : nullptr; }
void sz_free(ISzAllocPtr, void* a) { std::free(a); }
const ISzAlloc kAlloc = { sz_alloc, sz_free };

bool unpack_7z(const fs::path& src, const fs::path& dir, std::string& err) {
    static std::atomic<bool> crc_ready{false};
    if (!crc_ready.exchange(true)) CrcGenerateTable();
    FilePtr f(open_file(src, false));
    if (!f) { err = "can't open " + src.u8string(); return false; }
    SeekFile sf; sf.vt.Read = sz_read; sf.vt.Seek = sz_seek; sf.f = f.get();
    CLookToRead2 look;
    LookToRead2_CreateVTable(&look, False);
    std::vector<Byte> lookbuf(1 << 18);
    look.buf = lookbuf.data(); look.bufSize = lookbuf.size();
    look.realStream = &sf.vt;
    LookToRead2_INIT(&look);

    CSzArEx db;
    SzArEx_Init(&db);
    if (SzArEx_Open(&db, &look.vt, &kAlloc, &kAlloc) != SZ_OK) {
        SzArEx_Free(&db, &kAlloc);
        err = "not a readable 7z file";
        return false;
    }
    // a solid block is decoded whole into memory, then each file written out
    UInt32 block = 0xFFFFFFFF; Byte* out_buf = nullptr; size_t out_size = 0;
    bool ok = true;
    std::vector<UInt16> name16;
    for (UInt32 i = 0; i < db.NumFiles && ok; ++i) {
        if (SzArEx_IsDir(&db, i)) continue;
        const size_t nlen = SzArEx_GetFileNameUtf16(&db, i, nullptr);
        name16.assign(nlen, 0);
        SzArEx_GetFileNameUtf16(&db, i, name16.data());
        std::u16string name(name16.begin(), name16.end());
        while (!name.empty() && name.back() == 0) name.pop_back();
        for (auto& c : name) if (c == u'\\') c = u'/';
        const fs::path dest = safe_member(dir, fs::path(name));
        if (dest.empty()) continue;
        size_t offset = 0, got = 0;
        const SRes r = SzArEx_Extract(&db, &look.vt, i, &block, &out_buf, &out_size, &offset, &got, &kAlloc, &kAlloc);
        if (r != SZ_OK) {
            err = r == SZ_ERROR_MEM ? "not enough memory to unpack the 7z file"
                : r == SZ_ERROR_UNSUPPORTED ? "the 7z file uses a method that can't be read (encrypted, or not LZMA/LZMA2/PPMd?)"
                : "unpacking the 7z file failed (damaged?)";
            ok = false; break;
        }
        std::error_code ec;
        fs::create_directories(dest.parent_path(), ec);
        FilePtr out(open_file(dest, true));
        if (!out || std::fwrite(out_buf + offset, 1, got, out.get()) != got || std::fflush(out.get()) != 0) {
            err = "writing " + dest.u8string() + " failed (disk full?)"; ok = false;
        }
    }
    ISzAlloc_Free(&kAlloc, out_buf);
    SzArEx_Free(&db, &kAlloc);
    return ok;
}

// ---- choosing the image -----------------------------------------------------

// In an unpacked archive: a .cue (first by name), else a .chd, else the
// largest .iso/.bin/.img.
fs::path pick_image(const fs::path& dir) {
    std::vector<fs::path> cues, chds; fs::path best; uintmax_t best_size = 0;
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(dir, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        const auto e = lower_ext(it->path());
        if (e == ".cue") cues.push_back(it->path());
        else if (e == ".chd") chds.push_back(it->path());
        else if (e == ".iso" || e == ".bin" || e == ".img") {
            const auto s = it->file_size(ec);
            if (s > best_size) { best_size = s; best = it->path(); }
        }
    }
    std::sort(cues.begin(), cues.end());
    std::sort(chds.begin(), chds.end());
    if (!cues.empty()) return cues.front();
    if (!chds.empty()) return chds.front();
    return best;
}

fs::path new_folder(const fs::path& parent) {
    std::mt19937_64 rng(uint64_t(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::error_code ec;
    for (int tries = 0; tries < 100; ++tries) {
        char name[32];
        std::snprintf(name, sizeof name, "tdo_disc_%08x", unsigned(rng()));
        fs::path p = parent / name;
        if (fs::create_directories(p, ec)) return p;
    }
    return {};
}

} // namespace

bool is_packed_disc(const fs::path& p) {
    const auto e = lower_ext(p);
    return e == ".chd" || e == ".zip" || e == ".7z" || e == ".rar";
}

UnpackedDisc::~UnpackedDisc() { close(); }

void UnpackedDisc::close() {
    if (!dir_.empty() && !keep_) { std::error_code ec; fs::remove_all(dir_, ec); }
    dir_.clear(); image_.clear();
}

bool UnpackedDisc::open(const fs::path& packed, std::string& err, const Log& log,
                        const fs::path& work_dir, bool keep) {
    keep_ = keep;
    std::error_code ec;
    if (!fs::is_regular_file(packed, ec)) { err = "can't find " + packed.u8string(); return false; }
    fs::path parent = work_dir.empty() ? fs::temp_directory_path(ec) : work_dir;
    fs::create_directories(parent, ec);
    dir_ = keep ? parent : new_folder(parent);
    if (dir_.empty()) { err = "can't make a temporary folder in " + parent.u8string(); return false; }

    const auto e = lower_ext(packed);
    const std::string kind = e == ".chd" ? "CHD" : e == ".zip" ? "ZIP" : e == ".7z" ? "7z" : "RAR";
    if (log) log("Unpacking " + kind + " " + packed.filename().u8string() + " ...");
    if (e == ".chd") {
        image_ = dir_ / (packed.stem().u8string() + ".iso");
        if (!unpack_chd(packed, image_, err)) return false;
    } else {
        const fs::path files = dir_ / "files";
        fs::create_directories(files, ec);
        bool ok = e == ".zip" ? unpack_zip(packed, files, err)
                : e == ".7z"  ? unpack_7z(packed, files, err)
                : e == ".rar" ? unpack_rar(packed, files, err)
                : (err = "not a packed disc: " + packed.u8string(), false);
        if (!ok) return false;
        image_ = pick_image(files);
        if (image_.empty()) { err = "no disc image (.cue, .iso, .bin, .img or .chd) inside " + packed.filename().u8string(); return false; }
        if (lower_ext(image_) == ".chd") {
            const fs::path iso = dir_ / (image_.stem().u8string() + ".iso");
            if (log) log("Unpacking CHD " + image_.filename().u8string() + " from the archive ...");
            if (!unpack_chd(image_, iso, err)) return false;
            fs::remove(image_, ec);
            image_ = iso;
        }
    }
    if (log) log("Unpacked disc image -> " + image_.u8string());
    return true;
}

} // namespace tdo
