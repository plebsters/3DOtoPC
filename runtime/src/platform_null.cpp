// platform_null.cpp - headless platform for tests and non-Windows builds.
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif
#include "tdort/platform.h"
#include <chrono>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace tdort {

namespace {
struct NullPlatform : Platform {
    // headless runs stop after ~10 s of guest time (TDORT_FRAMES=n to change)
    int frames_left = std::getenv("TDORT_FRAMES") ? std::atoi(std::getenv("TDORT_FRAMES")) : 600;
    int frame = 0;
    bool scripted = std::getenv("TDORT_TEST_INPUT") != nullptr;
    std::set<int> snaps = parse_snaps();
    // TDORT_SNAP=120,300: write snap_<frame>.bmp for those frames (debugging).
    static std::set<int> parse_snaps() {
        std::set<int> out;
        if (const char* e = std::getenv("TDORT_SNAP")) {
            std::string s(e), cur;
            for (char ch : s + ",") { if (ch == ',') { if (!cur.empty()) out.insert(std::atoi(cur.c_str())); cur.clear(); } else cur += ch; }
        }
        return out;
    }
    static void write_bmp(const char* path, const uint32_t* px, int w, int h) {
        FILE* f = std::fopen(path, "wb");
        if (!f) return;
        const uint32_t row = uint32_t(w) * 3, pad = (4 - row % 4) % 4, size = 54 + (row + pad) * uint32_t(h);
        uint8_t hdr[54] = {'B', 'M'};
        auto put = [&](int off, uint32_t v) { for (int i = 0; i < 4; ++i) hdr[off + i] = uint8_t(v >> (8 * i)); };
        put(2, size); put(10, 54); put(14, 40); put(18, uint32_t(w)); put(22, uint32_t(h));
        hdr[26] = 1; hdr[28] = 24;
        std::fwrite(hdr, 1, 54, f);
        for (int y = h - 1; y >= 0; --y) {
            for (int x = 0; x < w; ++x) {
                uint32_t p = px[y * w + x];
                uint8_t b[3] = {uint8_t(p), uint8_t(p >> 8), uint8_t(p >> 16)};
                std::fwrite(b, 1, 3, f);
            }
            static const uint8_t z[3] = {0, 0, 0};
            std::fwrite(z, 1, pad, f);
        }
        std::fclose(f);
    }
    // TDORT_RECORD=dir: for tools/reference/compare.py, the same files the
    // emulator runner writes: frames.tsv (frame, picture hash, size), thumbs.bin
    // (40x30 RGB of every frame), sound.wav, and the TDORT_SNAP pictures.
    std::string rec_dir = std::getenv("TDORT_RECORD") ? std::getenv("TDORT_RECORD") : "";
    FILE* rec_frames = nullptr;
    FILE* rec_thumbs = nullptr;
    std::string snap_path(int n) const {
        std::string name = "snap_" + std::to_string(n) + ".bmp";
        return rec_dir.empty() ? name : rec_dir + "/" + name;
    }
    // TDORT_RECORD_VIDEO=file: every frame as raw RGB (24-bit) for a video
    // encoder (a named pipe into ffmpeg works).
    FILE* rec_video = nullptr;
    bool rec_video_tried = false;
    void record_video(const uint32_t* px, int w, int h) {
        if (!rec_video_tried) {
            rec_video_tried = true;
            if (const char* v = std::getenv("TDORT_RECORD_VIDEO")) {
                if (std::strcmp(v, "-") == 0) {      // "-": stdout, for a pipe into ffmpeg (logs go to stderr)
#ifdef _WIN32
                    _setmode(_fileno(stdout), _O_BINARY);
#endif
                    rec_video = stdout;
                } else {
                    rec_video = std::fopen(v, "wb");
                }
            }
        }
        if (!rec_video) return;
        std::vector<uint8_t> row(size_t(w) * 3);
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                const uint32_t p = px[size_t(y) * w + x];
                row[x * 3] = uint8_t(p >> 16); row[x * 3 + 1] = uint8_t(p >> 8); row[x * 3 + 2] = uint8_t(p);
            }
            std::fwrite(row.data(), 1, row.size(), rec_video);
        }
    }
    void record(const uint32_t* px, int w, int h) {
        record_video(px, w, h);
        if (rec_dir.empty()) return;
        if (!rec_frames) {
            rec_frames = std::fopen((rec_dir + "/frames.tsv").c_str(), "w");
            rec_thumbs = std::fopen((rec_dir + "/thumbs.bin").c_str(), "wb");
            if (!rec_frames || !rec_thumbs) { rec_dir.clear(); return; }
        }
        constexpr int TW = 40, TH = 30;
        // A PAL game's picture is already its whole 288-line field (see
        // DisplayScreen); with TDORT_OLD_PAL_FIELD=1 it is the top 240 lines
        // of it, and the thumbnail is taken as from the whole field so it
        // lines up with the console's (Syndicate's PAL demo matched in 8% of
        // frames with its picture stretched over the full height).
        static const bool old_rec = std::getenv("TDORT_OLD_REC_FPS") != nullptr;
        static const bool old_field = std::getenv("TDORT_OLD_PAL_FIELD") != nullptr;
        const int th = (hz == 50 && h < 288 && !old_rec && old_field) ? 288 : h;
        uint64_t hash = 1469598103934665603ull;
        std::vector<uint32_t> acc(TW * TH * 3, 0), cnt(TW * TH, 0);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const uint32_t p = px[size_t(y) * w + x];
                const uint8_t c[3] = {uint8_t(p >> 16), uint8_t(p >> 8), uint8_t(p)};
                for (uint8_t v : c) { hash ^= v; hash *= 1099511628211ull; }
                const int t = (y * TH / th) * TW + x * TW / w;
                acc[t * 3] += c[0]; acc[t * 3 + 1] += c[1]; acc[t * 3 + 2] += c[2]; ++cnt[t];
            }
        uint8_t thumb[TW * TH * 3];
        for (int t = 0; t < TW * TH; ++t)
            for (int k = 0; k < 3; ++k) thumb[t * 3 + k] = uint8_t(cnt[t] ? acc[t * 3 + k] / cnt[t] : 0);
        std::fprintf(rec_frames, "%d\t%016llx\t%dx%d\n", frame - 1, (unsigned long long)hash, w, h);
        std::fwrite(thumb, 1, sizeof thumb, rec_thumbs);
    }
    bool open(const char*, int, int) override { return true; }
    bool pump() override { ++frame; return frames_left-- > 0; }
    // TDORT_PRESS="1900-1910:P,2000-2005:A": hold buttons on frame ranges
    // (U D L R A B C P=play/start X=stop l r). For headless testing.
    struct Press { int from, to; uint32_t bits; };
    std::vector<Press> presses = parse_presses();
    static std::vector<Press> parse_presses(const char* var = "TDORT_PRESS") {
        std::vector<Press> out;
        const char* e = std::getenv(var);
        if (!e) return out;
        std::string s(e), item;
        // TDORT_PRESS=@file: the presses from a file, one or more a line, "#"
        // starting a comment (what TDORT_RECORD_INPUT writes).
        if (!s.empty() && s[0] == '@') {
            std::ifstream in(s.substr(1));
            std::string line, all;
            while (std::getline(in, line)) {
                line = line.substr(0, line.find('#'));
                for (char& ch : line) if (ch == ' ' || ch == '\t' || ch == '\r') ch = ',';
                all += line + ",";
            }
            s = all;
        }
        for (char ch : s + ",") {
            if (ch != ',') { item += ch; continue; }
            auto colon = item.find(':'), dash = item.find('-');
            if (colon != std::string::npos) {
                Press p{};
                p.from = std::atoi(item.c_str());
                p.to = dash != std::string::npos && dash < colon ? std::atoi(item.c_str() + dash + 1) : p.from;
                for (char b : item.substr(colon + 1)) {
                    switch (b) {
                    case 'U': p.bits |= PadUp; break;   case 'D': p.bits |= PadDown; break;
                    case 'L': p.bits |= PadLeft; break; case 'R': p.bits |= PadRight; break;
                    case 'A': p.bits |= PadA; break;    case 'B': p.bits |= PadB; break;
                    case 'C': p.bits |= PadC; break;    case 'P': p.bits |= PadP; break;
                    case 'X': p.bits |= PadX; break;    case 'l': p.bits |= PadL; break;
                    case 'r': p.bits |= PadR; break;
                    }
                }
                out.push_back(p);
            }
            item.clear();
        }
        return out;
    }
    // TDORT_TEST_INPUT=1: hold A on frames 60-89 (used by the tests). The
    // features test sets up its listener after its timer and thread checks,
    // past frame 10 since a 2-field wait takes 2 frames; a press already held
    // then sends no "pressed" event.
    // TDORT_PRESS2: the same for a second control pad (player 2), which is
    // plugged in whenever TDORT_PRESS2 is set.
    std::vector<Press> presses2 = parse_presses("TDORT_PRESS2");
    bool has_pad2() override { return std::getenv("TDORT_PRESS2") != nullptr; }
    uint32_t pad2() override {
        uint32_t b = 0;
        for (auto& p : presses2) if (frame >= p.from && frame <= p.to) b |= p.bits;
        return b;
    }
    // TDORT_TEST_REWIND=<from>-<to>: hold rewind on those loop turns (tests;
    // rewind is otherwise only in the window).
    int rw_from = -1, rw_to = -1;
    bool rw_parsed = false;
    bool keeps_rewind() override {
        if (!rw_parsed) {
            rw_parsed = true;
            if (const char* e = std::getenv("TDORT_TEST_REWIND")) std::sscanf(e, "%d-%d", &rw_from, &rw_to);
        }
        return rw_from >= 0;
    }
    bool rewinding() override { return keeps_rewind() && frame >= rw_from && frame <= rw_to; }
    uint32_t pad() override {
        uint32_t b = (scripted && frame >= 60 && frame < 90) ? PadA : 0;
        for (auto& p : presses) if (frame >= p.from && frame <= p.to) b |= p.bits;
        return b;
    }
    void present(const uint32_t* px, int w, int h) override {
        // Touch the picture's first and last pixel every frame, as the window
        // does, so a bad picture pointer fails headless tests too.
        static volatile uint32_t sink;
        sink = px[0] ^ px[size_t(w) * h - 1];
        if (snaps.count(frame)) write_bmp(snap_path(frame).c_str(), px, w, h);
        record(px, w, h);
    }
    // TDORT_WAV=file.wav records the game's sound (for checking audio headless).
    FILE* wav = nullptr;
    uint32_t wav_bytes = 0;
    void queue_audio(const int16_t* stereo, int frames) override {
        std::string path = std::getenv("TDORT_WAV") ? std::getenv("TDORT_WAV")
                         : rec_dir.empty() ? "" : rec_dir + "/sound.wav";
        if (path.empty()) return;
        if (!wav) {
            if (!(wav = std::fopen(path.c_str(), "wb"))) return;
            uint8_t hdr[44] = {};
            std::fwrite(hdr, 1, 44, wav);
        }
        for (int i = 0; i < frames * 2; ++i) {   // little-endian 16-bit
            const uint16_t v = uint16_t(stereo[i]);
            std::fputc(v & 0xFF, wav); std::fputc(v >> 8, wav);
        }
        wav_bytes += uint32_t(frames) * 4;
    }
    ~NullPlatform() override {
        if (rec_video && rec_video != stdout) std::fclose(rec_video);
        else if (rec_video) std::fflush(rec_video);
        if (rec_frames) std::fclose(rec_frames);
        if (rec_thumbs) std::fclose(rec_thumbs);
        if (!rec_dir.empty()) {
            if (FILE* f = std::fopen((rec_dir + "/info.txt").c_str(), "w")) {
                // A PAL game records 50 frames a second (TDORT_OLD_REC_FPS=1: always
                // written as 60, as before). Syndicate's PAL demo looked 20% fast
                // beside the console with its 50 frames taken as 60.
                const unsigned fps = std::getenv("TDORT_OLD_REC_FPS") ? 60u : unsigned(hz);
                std::fprintf(f, "source\tconverted\nfps\t%u\nframes\t%d\nsamples\t%u\noffset\t0\n", fps, frame, wav_bytes / 4);
                if (widest) std::fprintf(f, "display_width\t%d\n", widest);
                std::fclose(f);
            }
        }
        if (!wav) return;
        auto le32 = [](uint8_t* p, uint32_t v) { for (int i = 0; i < 4; ++i) p[i] = uint8_t(v >> (8 * i)); };
        uint8_t h[44] = {'R','I','F','F',0,0,0,0,'W','A','V','E','f','m','t',' ',16,0,0,0,1,0,2,0,
                         0,0,0,0,0,0,0,0,4,0,16,0,'d','a','t','a',0,0,0,0};
        le32(h + 4, 36 + wav_bytes); le32(h + 24, 44100); le32(h + 28, 44100 * 4); le32(h + 40, wav_bytes);
        std::fseek(wav, 0, SEEK_SET); std::fwrite(h, 1, 44, wav); std::fclose(wav);
    }
    // The game's field rate, for the recording's info: a PAL game runs at 50.
    uint32_t hz = 60;
    // The widest screen shown, for the recording's info: a PAL game with
    // 384-wide screens is compared with the console in its 384-wide mode.
    int widest = 0;
    void note_display_width(int w) override { if (w > widest) widest = w; }
    void wait_frame(uint32_t h) override { if (h) hz = h; }
};
} // namespace

#if !defined(_WIN32)
std::unique_ptr<Platform> make_platform(bool) { return std::make_unique<NullPlatform>(); }
#else
std::unique_ptr<Platform> make_null_platform() { return std::make_unique<NullPlatform>(); }
#endif

} // namespace tdort
