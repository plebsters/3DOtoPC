// 3do_to_pc_cli.cpp - "3DO to PC CLI" command-line front end (the GUI calls the same C API).
#include "tdo/api.h"
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

static void on_log(int level, const char* msg, void*) {
    static const char* tag[3] = {"", "warning: ", "error: "};
    std::fprintf(level ? stderr : stdout, "%s%s\n", tag[level < 0 || level > 2 ? 0 : level], msg);
}

static void usage() {
    std::puts("usage:\n"
              "  \"3DO to PC CLI\" inspect <disc.iso>\n"
              "  \"3DO to PC CLI\" convert <disc.iso> <out_dir> [--name N] [--runtime DIR] [--hints FILE]\n"
              "                 [--launchme PATH] [--no-build] [--debug] [--no-scan] [--cover IMAGE]\n"
              "                 [--disc DISC2] [--disc DISC3] ...   (other discs of the game)\n"
              "  \"3DO to PC CLI\" cover <disc.iso> <cover.png>   (the cover art a conversion would use)\n"
              "  \"3DO to PC CLI\" unpack <disc.chd|.zip|.7z|.rar> <out_dir>   (prints the disc image's path)\n"
              "  \"3DO to PC CLI\" toolchain\n"
              "  \"3DO to PC CLI\" textures <game folder>   (the pictures in its disc files, for an HD texture pack)\n"
              "  \"3DO to PC CLI\" version     (\"3DO to PC build <fingerprint>\"; games record it in game.cfg)\n"
              "A disc can be an .iso, .bin, .img or .cue, a .chd, a .zip, .7z or .rar holding one,\n"
              "or a folder of the disc's files.");
}

int main(int argc, char** argv) {
    if (argc < 2) { usage(); return 1; }
    const std::string cmd = argv[1];
    if (cmd == "inspect" && argc >= 3) return tdo_inspect(argv[2], on_log, nullptr);
    if (cmd == "cover" && argc >= 4) {
        char src[512];
        const int rc = tdo_find_cover(argv[2], argv[3], src, sizeof src);
        if (rc == 0) std::printf("Cover from %s, written to %s\n", src, argv[3]);
        else if (rc == 1) std::puts("No cover: no image beside the disc and no title picture on it.");
        else std::puts("error: could not read the disc or write the image");
        return rc;
    }
    if (cmd == "unpack" && argc >= 4) {
        char img[4096];
        const int rc = tdo_unpack_disc(argv[2], argv[3], img, sizeof img, on_log, nullptr);
        if (rc == 0) std::printf("Image: %s\n", img);
        return rc;
    }
    if (cmd == "textures" && argc >= 3) {
        const int n = tdo_collect_textures(argv[2], on_log, nullptr);
        return n < 0 ? 2 : 0;
    }
    if (cmd == "version") { std::printf("%s\n", tdo_version()); return 0; }
    if (cmd == "toolchain") {
        char buf[1024]; int rc = tdo_detect_toolchain(buf, sizeof buf);
        std::puts(buf); return rc;
    }
    if (cmd == "convert" && argc >= 4) {
        tdo_convert_options o{};
        o.disc_path = argv[2]; o.output_dir = argv[3];
        o.build = 1; o.scan_prologues = 1; o.release = 1;
        std::vector<std::string> discs;
        for (int i = 4; i < argc; ++i) {
            std::string a = argv[i];
            auto next = [&]() -> const char* { return i + 1 < argc ? argv[++i] : nullptr; };
            if (a == "--disc") { if (const char* d = next()) discs.push_back(d); }
            else if (a == "--name") o.game_name = next();
            else if (a == "--runtime") o.runtime_dir = next();
            else if (a == "--hints") o.hints_path = next();
            else if (a == "--launchme") o.launch_me = next();
            else if (a == "--no-build") o.build = 0;
            else if (a == "--debug") o.release = 0;
            else if (a == "--no-scan") o.scan_prologues = 0;
            else if (a == "--cover") o.cover_path = next();
            else { usage(); return 1; }
        }
        // Disc folders left from an earlier conversion would count as extra
        // discs: remove those beyond the ones given this time.
        for (int k = int(discs.size()) + 2; k < 16; ++k) {
            const std::filesystem::path stale = std::filesystem::u8path(std::string(o.output_dir) + "/data_disc" + std::to_string(k));
            std::error_code ec;
            if (std::filesystem::exists(stale, ec)) {
                std::filesystem::remove_all(stale, ec);
                std::printf("Removed %s (from an earlier conversion)\n", stale.u8string().c_str());
            }
        }
        // Other discs first: unpacking them takes seconds, the build minutes.
        for (size_t k = 0; k < discs.size(); ++k) {
            const std::string dest = std::string(o.output_dir) + "/data_disc" + std::to_string(k + 2);
            std::printf("Disc %zu: %s\n", k + 2, discs[k].c_str());
            if (int rc = tdo_extract_disc(discs[k].c_str(), dest.c_str(), on_log, nullptr)) return rc;
        }
        return tdo_convert(&o, on_log, nullptr, nullptr);
    }
    usage();
    return 1;
}
