// pipeline.cpp - the conversion pipeline behind the C API.
#include "tdo/api.h"
#include "tdo/opera_fs.h"
#include "tdo/recomp.h"
#include "tdo/toolchain.h"
#include "cover.h"
#include "tdort/aif.h"
#include <algorithm>
#include <functional>
#include <vector>
#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
#include <iterator>
#include "changed_file.h"
#include "disc_source.h"
#include "tdo_build_id.h"

namespace fs = std::filesystem;

namespace {

// The image a .cue sheet's FILE line names, next to the sheet. Forgiving: stray
// quotes around the name (FILE ""name.iso" BINARY) are dropped, and when the
// named file isn't there, an image with the sheet's own name is used (sheets
// whose image was renamed). Empty when the sheet has no FILE line.
fs::path cue_image(const fs::path& cue_path) {
    std::ifstream cue(cue_path);
    std::string line, name;
    while (std::getline(cue, line)) {
        auto f = line.find("FILE");
        if (f == std::string::npos) continue;
        auto q1 = line.find('"', f), q2 = line.rfind('"');
        if (q1 == std::string::npos || q2 <= q1) continue;
        name = line.substr(q1 + 1, q2 - q1 - 1);
        while (!name.empty() && (name.front() == '"' || name.front() == ' ')) name.erase(0, 1);
        while (!name.empty() && (name.back() == '"' || name.back() == ' ')) name.pop_back();
        if (!name.empty()) break;
    }
    if (name.empty()) return {};
    fs::path img = cue_path.parent_path() / fs::u8path(name);
    std::error_code ec;
    if (!fs::exists(img, ec)) {
        for (const char* ext : {".iso", ".bin", ".img"}) {
            fs::path alt = cue_path; alt.replace_extension(ext);
            if (fs::exists(alt, ec)) return alt;
        }
    }
    return img;
}

struct Ctx {
    tdo_log_cb log; tdo_progress_cb prog; void* user;
    void info(const std::string& s)  const { if (log) log(TDO_LOG_INFO, s.c_str(), user); }
    void warn(const std::string& s)  const { if (log) log(TDO_LOG_WARN, s.c_str(), user); }
    void error(const std::string& s) const { if (log) log(TDO_LOG_ERROR, s.c_str(), user); }
    void progress(int stage, float f) const { if (prog) prog(stage, f, user); }
};

// A disc packed in a CHD, ZIP, 7z or RAR file is unpacked into `holder` (a
// temporary folder inside `work`, or the system's temporary folder), and
// `input` becomes the image found there. Other inputs are left as they are.
bool unpack_if_packed(fs::path& input, tdo::UnpackedDisc& holder, const Ctx& cx, const fs::path& work = {}) {
    std::error_code ec;
    if (fs::is_directory(input, ec) || !tdo::is_packed_disc(input)) return true;
    std::string err;
    if (!holder.open(input, err, [&](const std::string& m) { cx.info(m); }, work)) {
        cx.error(err);
        return false;
    }
    input = holder.path();
    return true;
}


std::string fmt(const char* f, ...) {
    char b[1024]; va_list ap; va_start(ap, f); std::vsnprintf(b, sizeof b, f, ap); va_end(ap); return b;
}

// The program's name: letters, digits, '_' and '-', with tags in brackets
// ("(1993)(Electronic Arts)(US)[!]") and a subtitle after " - " left out, and at
// most 40 characters. A long name pushes Visual Studio's object-file paths past
// 250 characters, because it appears twice in each of them.
std::string sanitize(const std::string& s) {
    std::string t; int depth = 0;
    for (char ch : s) {
        if (ch == '(' || ch == '[') { ++depth; continue; }
        if ((ch == ')' || ch == ']') && depth > 0) { --depth; continue; }
        if (depth == 0) t += ch;
    }
    if (size_t d = t.find(" - "); d != std::string::npos && d > 0) t.erase(d);
    std::string o;
    for (char ch : t) {
        const char c = (std::isalnum((unsigned char)ch) || ch == '_' || ch == '-') ? ch : '_';
        if (c == '_' && (o.empty() || o.back() == '_')) continue;
        o += c;
    }
    while (!o.empty() && o.back() == '_') o.pop_back();
    if (o.size() > 40) { o.resize(40); while (!o.empty() && o.back() == '_') o.pop_back(); }
    return o.empty() ? "Game" : o;
}

std::string lower(std::string s) { for (auto& ch : s) ch = char(std::tolower((unsigned char)ch)); return s; }
bool ieq(const std::string& a, const std::string& b) { return lower(a) == lower(b); }

std::string cmake_path(const fs::path& p) { return p.generic_u8string(); }

// The game's build. With a prebuilt runtime library (the converter's cache),
// only the game's own translated code and main.cpp are compiled; otherwise
// the runtime is built along with the game.
// Returns true if CMakeLists.txt changed (see changed_file.h).
bool write_game_cmake(const fs::path& out, const std::string& exe, const fs::path& runtime,
                      const fs::path& prebuilt_lib = {}) {
    // The translated code is compiled with -O1: it compiles about 30% faster
    // than -O2 (Crash 'n Burn 90 s -> 66 s, Gex 174 s -> 120 s) and the games
    // ran no slower (3000 frames of each, same pictures). Most of a frame is
    // the runtime's work (cels, sound), which keeps -O2. MSVC keeps /O2, as
    // its /O1 means "smallest code". TDO_OLD_O2=1: -O2 as before.
    const char* gen_opt = std::getenv("TDO_OLD_O2") ? "-O2" : "-O1";
    tdo::ChangedFile o(out / "CMakeLists.txt");
    o << "# Generated by 3DO to PC.\n"
         "cmake_minimum_required(VERSION 3.16)\n"
         "project(" << exe << " CXX)\n"
         "set(CMAKE_CXX_STANDARD 17)\n"
         "set(CMAKE_CXX_STANDARD_REQUIRED ON)\n"
         "file(GLOB TDO_GENERATED CONFIGURE_DEPENDS \"${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp\")\n";
    if (!prebuilt_lib.empty()) {
        o << "# Runtime library prebuilt by the converter (cache): not rebuilt for each game.\n"
             "add_library(tdort STATIC IMPORTED)\n"
             "set_target_properties(tdort PROPERTIES IMPORTED_LOCATION \"" << cmake_path(prebuilt_lib) << "\"\n"
             "  INTERFACE_INCLUDE_DIRECTORIES \"" << cmake_path(runtime / "include") << "\")\n"
             "if(WIN32)\n  if(MSVC)\n    set_property(TARGET tdort APPEND PROPERTY INTERFACE_LINK_LIBRARIES xinput winmm)\n  else()  # MinGW (the bundled compiler): xinput.lib is xinput1_4\n    set_property(TARGET tdort APPEND PROPERTY INTERFACE_LINK_LIBRARIES xinput1_4 winmm)\n  endif()\nendif()\n"
             "add_executable(" << exe << " WIN32 ${TDO_GENERATED} \"" << cmake_path(runtime / "src" / "main.cpp") << "\")\n";
    } else {
        o << "add_subdirectory(\"" << cmake_path(runtime) << "\" tdort)\n"
             "add_executable(" << exe << " WIN32 ${TDO_GENERATED} $<TARGET_OBJECTS:tdort_main>)\n";
    }
    o << "target_link_libraries(" << exe << " PRIVATE tdort)\n"
         "if(MSVC)\n  target_compile_options(" << exe << " PRIVATE /bigobj /O2)\n"
         "else()\n  target_compile_options(" << exe << " PRIVATE " << gen_opt << ")\nendif()\n"

         "foreach(cfg \"\" _DEBUG _RELEASE _RELWITHDEBINFO _MINSIZEREL)\n"
         "  set_target_properties(" << exe << " PROPERTIES RUNTIME_OUTPUT_DIRECTORY${cfg} \"${CMAKE_CURRENT_SOURCE_DIR}\")\n"
         "endforeach()\n";
    return o.close();
}

// The runtime library is the same for every game, so it is compiled once per
// runtime version and toolchain and kept in a cache folder next to the
// converter (or in the temp folder). The key covers every runtime source file
// and the compiler setup, so a new runtime or a new compiler builds afresh.
// Returns the library's path, or empty (the caller then builds it with the game).
fs::path prebuilt_runtime(const fs::path& runtime, const tdo::Toolchain& tc, const std::string& cfg,
                          const std::string& pre, const std::function<void(const std::string&)>& echo, const Ctx& cx) {
    if (std::getenv("TDO_NO_RUNTIME_CACHE")) return {};
    std::vector<std::pair<std::string, fs::path>> files;
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(runtime, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        const fs::path rel = fs::relative(it->path(), runtime, ec);
        const std::string r = rel.generic_u8string();
        if (r.rfind("src/", 0) != 0 && r.rfind("include/", 0) != 0 && r != "CMakeLists.txt") continue;
        files.push_back({r, it->path()});
    }
    if (files.empty()) return {};
    std::sort(files.begin(), files.end());
    std::vector<uint8_t> all;
    auto add = [&](const std::string& t) { all.insert(all.end(), t.begin(), t.end()); all.push_back(0); };
    add(tc.description); add(tc.generator); add(cfg);
    for (const auto& a : tc.configure_args) add(a);
    for (const auto& [r, p] : files) {
        add(r);
        std::ifstream f(p, std::ios::binary);
        all.insert(all.end(), std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    }
    const std::string key = tdort::fnv1a64_hex(all);

    fs::path roots[] = {fs::u8path(tdo::module_dir()) / "cache", fs::temp_directory_path(ec) / "3DOtoPC-cache"};
    for (const fs::path& root : roots) {
        if (root.empty()) continue;
        const fs::path dir = root / ("runtime-" + key);
        const fs::path stamp = dir / "ready.txt";
        if (fs::exists(stamp, ec)) {
            std::ifstream in(stamp);
            std::string lib;
            std::getline(in, lib);
            if (!lib.empty() && fs::exists(fs::u8path(lib), ec)) {
                cx.info("Runtime library: cached (" + key + ")");
                return fs::u8path(lib);
            }
        }
        fs::create_directories(dir, ec);
        if (ec || !fs::is_directory(dir)) continue;   // not writable: try the next place
        cx.info("Runtime library: building it once for this runtime version (later conversions reuse it)");
        const fs::path b = dir / "build";
        std::string conf = pre + "\"" + tc.cmake + "\" -S \"" + runtime.u8string() + "\" -B \"" + b.u8string() + "\"";
        if (!tc.generator.empty()) conf += " -G \"" + tc.generator + "\"";
        conf += " -DCMAKE_BUILD_TYPE=" + cfg;
        for (auto& arg : tc.configure_args) conf += " " + arg;
        if (tdo::run_command(conf, dir.u8string(), echo) != 0) { cx.info("Runtime library: configure failed; building it with the game"); return {}; }
        const std::string build = pre + "\"" + tc.cmake + "\" --build \"" + b.u8string() + "\" --config " + cfg + " --target tdort --parallel";
        if (tdo::run_command(build, dir.u8string(), echo) != 0) { cx.info("Runtime library: build failed; building it with the game"); return {}; }
        fs::path lib;
        for (auto it = fs::recursive_directory_iterator(b, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            const std::string n = it->path().filename().u8string();
            if (n == "libtdort.a" || n == "tdort.lib") { lib = it->path(); break; }
        }
        if (lib.empty()) return {};
        std::ofstream(stamp) << lib.u8string() << "\n";
        return lib;
    }
    return {};
}

int convert(const tdo_convert_options& opt, const Ctx& cx) {
    if (!opt.disc_path || !opt.output_dir) { cx.error("disc_path and output_dir are required"); return 1; }
    const fs::path out = fs::absolute(fs::u8path(opt.output_dir));   // commands run from inside it
    std::error_code ec;
    fs::create_directories(out, ec);

    // 1. Input: a disc image (.iso/.bin/.cue), a packed disc (.chd/.zip/.7z/.rar)
    //    or a folder of extracted disc files
    cx.progress(TDO_STAGE_OPEN, 0);
    std::string err;
    const std::string launch = opt.launch_me ? opt.launch_me : "LaunchMe";
    const fs::path data = out / "data";
    std::vector<uint8_t> exe_bytes;
    std::string volume_label;
    fs::path input = fs::u8path(opt.disc_path);
    tdo::UnpackedDisc unpacked;   // a .chd/.zip/.7z/.rar, unpacked next to the output; deleted afterwards
    if (!unpack_if_packed(input, unpacked, cx, out)) return 2;

    if (fs::is_directory(input, ec)) {
        // Folder input: find the executable (here or one level down), copy the tree.
        fs::path root;
        auto has_launch = [&](const fs::path& dir) {
            for (auto& de : fs::directory_iterator(dir, ec))
                if (de.is_regular_file(ec) && ieq(de.path().filename().u8string(), launch)) return true;
            return false;
        };
        if (has_launch(input)) root = input;
        else for (auto& de : fs::directory_iterator(input, ec))
            if (de.is_directory(ec) && has_launch(de.path())) { root = de.path(); break; }
        if (root.empty()) { cx.error("no " + launch + " found in folder " + input.u8string()); return 2; }
        cx.info("Using extracted game folder " + root.u8string());
        if (fs::equivalent(root, data, ec)) {
            // Re-converting a build from the game files it already holds
            // (after updating 3DO to PC): nothing to copy.
            cx.info("Reusing the game files already in " + data.u8string());
            ec.clear();
        } else {
            fs::remove_all(data, ec);
            fs::create_directories(data, ec);
            fs::copy(root, data, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
            if (ec) { cx.error("copying game files failed: " + ec.message()); return 3; }
        }
        cx.progress(TDO_STAGE_EXTRACT, 1);
        for (auto& de : fs::directory_iterator(data, ec))
            if (ieq(de.path().filename().u8string(), launch)) {
                std::ifstream f(de.path(), std::ios::binary);
                exe_bytes.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
                // the runtime looks for exactly "LaunchMe"
                if (de.path().filename().u8string() != "LaunchMe" && launch == "LaunchMe")
                    fs::rename(de.path(), data / "LaunchMe", ec);
                break;
            }
        volume_label = root.filename().u8string();
    } else {
        // .cue sheets point at the real image
        if (lower(input.extension().u8string()) == ".cue") {
            fs::path img = cue_image(input);
            if (img.empty()) { cx.error("no FILE entry in cue sheet " + input.u8string()); return 2; }
            input = img;
            cx.info("Cue sheet -> " + input.u8string());
        }
        tdo::OperaDisc disc;
        if (!disc.open(input.u8string(), err)) { cx.error(err); return 2; }
        const auto& v = disc.volume();
        volume_label = v.label;
        cx.info(fmt("Volume \"%s\": %u blocks, %zu entries", v.label.c_str(), v.block_count, disc.entries().size()));

        // 2. Extract
        if (!disc.extract_all(data.u8string(), err, [&](const tdo::OperaEntry&, size_t i, size_t n) {
                cx.progress(TDO_STAGE_EXTRACT, float(i) / float(n)); })) {
            cx.error(err); return 3;
        }
        cx.info("Extracted disc contents to " + data.u8string());
        unpacked.close();   // the unpacked image isn't needed for the build
        for (const auto& sk : disc.skipped())
            cx.info("skipped " + sk + ": another entry has the same name apart from case (the console uses the first)");

        // 3. Load the executable
        const tdo::OperaEntry* exe_entry = disc.find(launch);
        if (!exe_entry) { cx.error("executable not found on disc: " + launch); return 4; }
        if (!disc.read_file(*exe_entry, exe_bytes, err)) { cx.error(err); return 4; }
    }
    if (exe_bytes.empty()) { cx.error("could not read " + launch); return 4; }

    // Cover art (cover.png, and the .exe icon after the build): the one chosen
    // in the app, else an image beside the disc, else the disc's title picture.
    tdo::Image cover;
    std::string cover_src;
    {
        std::vector<uint8_t> bytes;
        if (opt.cover_path && *opt.cover_path) {
            if (tdo::load_image(fs::u8path(opt.cover_path), cover)) cover_src = fs::u8path(opt.cover_path).filename().u8string();
            else cx.warn(std::string("cover image could not be read: ") + opt.cover_path);
        }
        if (cover_src.empty()) cover_src = tdo::find_user_cover(fs::u8path(opt.disc_path), bytes, cover);
        if (cover_src.empty()) {
            std::ifstream bf(data / "BannerScreen", std::ios::binary);
            std::vector<uint8_t> banner((std::istreambuf_iterator<char>(bf)), std::istreambuf_iterator<char>());
            if (!banner.empty() && tdo::decode_banner(banner, cover)) cover_src = "the disc's title picture (BannerScreen)";
        }
        if (!cover_src.empty() && tdo::save_cover(cover, out / "cover.png")) cx.info("Cover: " + cover_src + ", saved as cover.png");
        else { cover = tdo::Image{}; cx.info("Cover: none found (put cover.jpg or <disc name>.png beside the disc to add one)"); }
    }
    tdort::AifImage img;
    if (!tdort::parse_aif(exe_bytes, img, err)) { cx.error(launch + ": " + err); return 4; }
    cx.info(fmt("%s: AIF %s-endian, base=%08X entry=%08X ro=%u rw=%u zi=%u%s",
                launch.c_str(), img.big_endian ? "big" : "little", img.image_base, img.entry,
                img.ro_size, img.rw_size, img.zi_size, img.compressed ? " (compressed!)" : ""));
    if (img.compressed)
        cx.warn("Image is compressed: static analysis only sees the decompressor; most code will be interpreted.");

    // 4. Analyze
    cx.progress(TDO_STAGE_ANALYZE, 0);
    tdo::AnalysisOptions aopt;
    aopt.scan_prologues = opt.scan_prologues != 0;
    if (opt.hints_path && *opt.hints_path) {
        aopt.extra_roots = tdo::read_hints(opt.hints_path);
        cx.info(fmt("Loaded %zu runtime hints", aopt.extra_roots.size()));
    }
    tdo::Analysis a = tdo::analyze(img, aopt);
    cx.info(fmt("Analysis: %zu blocks, %u instructions, %zu indirect jumps (resolved at run time)",
                a.blocks.size(), a.code_insns, a.indirect_sites.size()));
    tdo::write_listing(img, a, (out / "listing.txt").u8string());

    // 5. Emit
    cx.progress(TDO_STAGE_EMIT, 0);
    tdo::EmitOptions eopt;
    // With no name given: the disc's volume label, unless it is the generic
    // "CD-ROM" most discs carry; then the disc file's name up to its first
    // "(" or "[" (No-Intro style tags).
    std::string label = volume_label;
    if (label.empty() || ieq(label, "CD-ROM")) {
        std::string stem = fs::u8path(opt.disc_path).stem().u8string();
        if (size_t part = stem.rfind(".part"); part != std::string::npos && part + 5 < stem.size() &&
            stem.find_first_not_of("0123456789", part + 5) == std::string::npos)
            stem.erase(part);   // "Game.part1" of a multi-part RAR
        if (size_t cut = stem.find_first_of("(["); cut != std::string::npos && cut > 0) stem.erase(cut);
        while (!stem.empty() && stem.back() == ' ') stem.pop_back();
        if (!stem.empty()) label = stem;
    }
    eopt.game_name = (opt.game_name && *opt.game_name) ? opt.game_name : (label.empty() ? "3DO Game" : label);
    // 5b. game.cfg: settings the runtime reads at start. A disc file tagged
    // "(PAL)" (No-Intro style) is a PAL disc: the game runs at 50 fields a
    // second and is told it is on a PAL console (Way of the Warrior's European
    // disc refuses an NTSC one).
    {
        // Converting a game again from its own data folder (Update games in the
        // launcher, or by hand): the disc it first came from is in the old
        // game.cfg; its name's tags ("(PAL)", "(EU)") still decide, and it stays
        // the recorded disc.
        std::string disc_for_tags = opt.disc_path;
        std::string old_disc;
        {
            std::error_code ec;
            std::ifstream old(out / "game.cfg");
            std::string line;
            while (std::getline(old, line))
                if (line.rfind("disc=", 0) == 0) old_disc = line.substr(5);
            if (!old_disc.empty() && fs::is_directory(fs::u8path(opt.disc_path), ec) &&
                fs::equivalent(fs::u8path(opt.disc_path), data, ec))
                disc_for_tags = old_disc;
            else old_disc.clear();
        }
        std::string stem = fs::u8path(disc_for_tags).filename().u8string();
        for (char& ch : stem) ch = char(std::toupper((unsigned char)ch));
        // ...or a program that refuses NTSC in so many words: Powers Kingdom
        // (tagged only "(EU)") quits with "Unknown screen refresh rate 60".
        auto says = [&](const char* text) {
            const size_t n = std::strlen(text);
            for (size_t i = 0; i + n <= exe_bytes.size(); ++i) {
                size_t j = 0;
                while (j < n && std::tolower(exe_bytes[i + j]) == text[j]) ++j;
                if (j == n) return true;
            }
            return false;
        };
        // Battle Chess's European disc shows its "This is not a PAL TV system!"
        // picture (notpal.cel) on an NTSC console; converted as NTSC it ran at
        // 60 where a PAL console runs it at 50.
        // The program's own words only count for a disc not tagged as a US or
        // Japanese release, and not for a program that has an "NTSC only"
        // screen: Rise of the Robots' US disc has the same refresh-rate message
        // as Powers Kingdom but refuses a PAL console (game.cfg: display=ntsc).
        auto tagged = [&](const char* tag) {
            for (size_t i = stem.find('('); i != std::string::npos; i = stem.find('(', i + 1)) {
                const size_t e = stem.find(')', i);
                if (e == std::string::npos) break;
                const std::string t = stem.substr(i + 1, e - i - 1);
                // "(US-EU)" (No-Intro style) or "(USA, Europe)" (Redump)
                for (size_t k = 0; k < t.size();) {
                    size_t d = t.find_first_of("-,", k);
                    std::string part = t.substr(k, d == std::string::npos ? std::string::npos : d - k);
                    while (!part.empty() && part.front() == ' ') part.erase(part.begin());
                    while (!part.empty() && part.back() == ' ') part.pop_back();
                    if (part == tag) return true;
                    if (d == std::string::npos) break;
                    k = d + 1;
                }
            }
            return false;
        };
        const bool ntsc_release = (tagged("US") || tagged("JP") || tagged("USA") || tagged("JAPAN")) &&
                                  !tagged("EU") && !tagged("PAL");
        // A European release only (Redump "(Europe)", "(Germany)", No-Intro "(EU)"; not "(USA, Europe)",
        // which runs on both, nor "(NTSC Version)"): made for a PAL console, as on one.
        // Wolfenstein 3D's and Way of the Warrior's European discs show "can not run on
        // an NTSC 3DO" in a picture, so their programs' words don't tell. The player can
        // still set display=ntsc in game.cfg. TDO_OLD_EUROPE_NTSC=1: as before (NTSC).
        bool europe_only = false;
        if (!std::getenv("TDO_OLD_EUROPE_NTSC")) {
            bool eu = false;
            for (const char* t : {"EUROPE", "EU", "GERMANY", "FRANCE", "ITALY", "SPAIN", "UK", "NETHERLANDS", "SWEDEN"})
                eu = eu || tagged(t);
            bool other = false;
            for (const char* t : {"USA", "US", "JAPAN", "JP", "WORLD", "CANADA", "KOREA", "ASIA"})
                other = other || tagged(t);
            europe_only = eu && !other && stem.find("NTSC VERSION") == std::string::npos &&
                          stem.find("(NTSC)") == std::string::npos;
        }
        const bool pal = stem.find("(PAL)") != std::string::npos || europe_only ||
                         (!ntsc_release && !says("ntsc_only") && !says("ntsc only") &&
                          (says("unknown screen refresh rate") || says("european pal machine") || says("notpal.cel")));
        std::ofstream gc(out / "game.cfg", std::ios::trunc);
        gc << "# 3DO to PC game settings, read when the game starts.\n";
        gc << "# display=pal: a PAL disc (50 Hz); display=ntsc: 60 Hz.\n";
        gc << (pal ? "display=pal\n" : "display=ntsc\n");
        // The disc it came from, for the Compare tab (the game ignores it).
        std::error_code ec;
        const fs::path disc_abs = fs::absolute(fs::u8path(opt.disc_path), ec);
        gc << "# disc: the disc image this game was converted from.\n";
        gc << "disc=" << (!old_disc.empty() ? old_disc : ec ? opt.disc_path : disc_abs.u8string()) << "\n";
        // name and converter: for converting it again (the launcher's Update
        // games); converter is the fingerprint of the 3DO to PC that built it.
        gc << "name=" << eopt.game_name << "\n";
        gc << "converter=" << TDO_BUILD_ID << "\n";
        if (pal) cx.info("PAL disc: the game will run at 50 Hz");
    }
    // 5c. Known patches: patches worked out for a game (60 fps, see the
    // runtime's patches.cfg) go into its patches.cfg when the program holds the
    // bytes they expect (so another release of the disc gets none). A section
    // already in the file is left as it is.
    {
        struct Known { const char* name; const char* text; uint32_t addr; std::vector<uint8_t> expect; };
        static const std::vector<Known> known = {
            // Crash 'n Burn: a race waits for the screen until a computed number of
            // refreshes have passed since its last picture (2 or more); the patch
            // makes it 1, so with the faster console the switch gives it, each
            // refresh gets a new picture. The physics run on elapsed time.
            {"60 fps races (Crash 'n Burn)",
             "fps60=1\nexpect=00000CE0 E0597000 4A000001\nwrite=00000CE0 E3A07001 EA00000D\n",
             0x00000CE0, {0xE0, 0x59, 0x70, 0x00, 0x4A, 0x00, 0x00, 0x01}},
            // Killing Time: the game waits one refresh a picture and moves and
            // turns by elapsed time, so it needs no code change, only a faster
            // console: x4 gave 30 pictures a second, x6 gives 60. Recognised by
            // its program's first instructions (the call to its main at 0x4D6DC
            // fixes the program's layout); the section has no writes.
            {"60 fps (Killing Time)",
             "fps60=1\nboost=6\n",
             0x00000000, {0xE1, 0xA0, 0x00, 0x00, 0xEB, 0x01, 0x35, 0xB4, 0xEB, 0x00, 0x00, 0x0C, 0xEB, 0x00, 0x00, 0x3B}},
            // the same for the other release tested (program 323,844 bytes, its
            // main at 0x4D9B4)
            {"60 fps (Killing Time)",
             "fps60=1\nboost=6\n",
             0x00000000, {0xE1, 0xA0, 0x00, 0x00, 0xEB, 0x01, 0x36, 0x6A, 0xEB, 0x00, 0x00, 0x0C, 0xEB, 0x00, 0x00, 0x3B}},
            // Road Rash: drawing is a task of its own and the race runs on its
            // own clock, so like Killing Time it needs only speed: x6 gave 60
            // pictures a second in a race (about 11 on the console), and a user
            // found the race plays at its normal speed. Its program 490,012
            // bytes, main at 0x68B2C.
            {"60 fps (Road Rash)",
             "fps60=1\nboost=6\n",
             0x00000000, {0xE1, 0xA0, 0x00, 0x00, 0xEB, 0x01, 0xA2, 0xC8, 0xEB, 0x00, 0x00, 0x0C, 0xEB, 0x00, 0x00, 0x3B}},
            // BattleSport: speed only, like Road Rash. A user's log showed 60
            // new pictures a second in a match and the game playing normally.
            // Recognised by its LaunchMe (a 7,500-byte starter whose main is
            // at 0x1C34); the game itself is bsplay, which it starts.
            {"60 fps (BattleSport)",
             "fps60=1\nboost=6\n",
             0x00000000, {0xE1, 0xA0, 0x00, 0x00, 0xEB, 0x00, 0x07, 0x0A, 0xEB, 0x00, 0x00, 0x0C, 0xEB, 0x00, 0x00, 0x3B}},
            // Return Fire: speed only. A user's log showed 60 new pictures a
            // second in play and the game playing well. Recognised by its
            // LaunchMe (25,596 bytes, main at 0x60B8), which starts rfire.
            {"60 fps (Return Fire)",
             "fps60=1\nboost=6\n",
             0x00000000, {0xE1, 0xA0, 0x00, 0x00, 0xEB, 0x00, 0x18, 0x2B, 0xEB, 0x00, 0x00, 0x0C, 0xEB, 0x00, 0x00, 0x3B}},
            // Wolfenstein 3D: speed only. A user's log showed about 50 new
            // pictures a second in play (42-55) and turning felt normal (unlike
            // Doom, by the same porting team). Program 95,784 bytes, main at
            // 0x16C04.
            {"60 fps (Wolfenstein 3D)",
             "fps60=1\nboost=6\n",
             0x00000000, {0xE1, 0xA0, 0x00, 0x00, 0xEB, 0x00, 0x5A, 0xFE, 0xEB, 0x00, 0x00, 0x0C, 0xEB, 0x00, 0x00, 0x3B}},
            // Captain Quazar: speed only. A user's log showed 58-60 new pictures
            // a second and it plays well. Its LaunchMe is a 5 KB launcher
            // (cq_launch, starting cq_monitor and the levels), so the check is
            // its name at 0x320 rather than the header, which a launcher of the
            // same size could share.
            {"60 fps (Captain Quazar)",
             "fps60=1\nboost=6\n",
             0x00000320, {0x63, 0x71, 0x5F, 0x6C, 0x61, 0x75, 0x6E, 0x63, 0x68, 0x00, 0x00, 0x00, 0x63, 0x71, 0x5F, 0x6C}},
            // Demolition Man: speed only. A user's log showed about 52 new
            // pictures a second (60 fps on) and it played well. Program 179,312
            // bytes.
            {"60 fps (Demolition Man)",
             "fps60=1\nboost=6\n",
             0x00000000, {0xE1, 0xA0, 0x00, 0x00, 0xEB, 0x00, 0xAB, 0xC6, 0xEB, 0x00, 0x00, 0x0C, 0xEB, 0x00, 0x00, 0x3B}},
        };
        static const bool old_known = std::getenv("TDO_OLD_NO_KNOWN_PATCHES") != nullptr;   // as before: none written
        std::string existing;
        {
            std::ifstream pf(out / "patches.cfg");
            existing.assign(std::istreambuf_iterator<char>(pf), std::istreambuf_iterator<char>());
        }
        for (const Known& k : known) {
            if (old_known || k.addr < img.image_base) continue;
            const uint64_t off = uint64_t(k.addr - img.image_base);
            if (off + k.expect.size() > img.bytes.size() || std::memcmp(&img.bytes[off], k.expect.data(), k.expect.size()) != 0) continue;
            if (existing.find("[" + std::string(k.name) + "]") != std::string::npos) continue;
            std::ofstream pf(out / "patches.cfg", std::ios::app);
            if (existing.empty()) pf << "# Patches and cheats for this game (see the README, \"Patches and cheats\").\n";
            pf << "\n[" << k.name << "]\n" << k.text;
            existing += std::string("[") + k.name + "]";
            cx.info(std::string("patch added to patches.cfg: ") + k.name + " (the pause menu's 60 fps switches it on)");
        }
    }
    // 5a. Other programs on the disc(s): anything else in AIF format (movie
    // players, front ends, game parts loaded with LoadProgram / LoadCode).
    // Each is translated too and runs natively wherever the game loads it.
    std::vector<tdo::ModuleSource> modules;
    {
        // interp_hits.txt also lists spots in these programs that ran in the
        // interpreter ("m <file hash> <offset>"): extra roots for their analysis.
        std::map<std::string, std::vector<uint32_t>> module_hints;
        if (opt.hints_path && *opt.hints_path) module_hints = tdo::read_module_hints(opt.hints_path);
        std::set<std::string> seen{tdort::fnv1a64_hex(exe_bytes)};
        std::error_code ec;
        for (auto& top : fs::directory_iterator(out, ec)) {
            const std::string tn = top.path().filename().u8string();
            if (!top.is_directory(ec) || (tn != "data" && tn.rfind("data_disc", 0) != 0)) continue;
            for (auto it = fs::recursive_directory_iterator(top.path(), ec); it != fs::recursive_directory_iterator(); it.increment(ec)) {
                if (ec) break;
                // the disc's System folder holds the OS's own programs, which the runtime replaces
                if (it.depth() == 0 && it->is_directory(ec) && ieq(it->path().filename().u8string(), "System")) {
                    it.disable_recursion_pending();
                    continue;
                }
                if (!it->is_regular_file(ec)) continue;
                const uintmax_t size = it->file_size(ec);
                if (size < 256 || size > 4u * 1024 * 1024) continue;
                std::ifstream f(it->path(), std::ios::binary);
                uint8_t head[20] = {};
                if (!f.read(reinterpret_cast<char*>(head), sizeof head)) continue;
                // AIF: header word 4 is the exit SWI, word 3 a BL to the entry
                const uint32_t w3 = tdort::aif_word(head + 12, true), w4 = tdort::aif_word(head + 16, true);
                if ((w3 & 0xFF000000u) != 0xEB000000u || (w4 & 0xFFFF0000u) != 0xEF000000u) continue;
                f.seekg(0);
                std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
                const std::string h = tdort::fnv1a64_hex(bytes);
                if (!seen.insert(h).second) continue;
                tdo::ModuleSource m;
                std::string e;
                if (!tdort::parse_aif(bytes, m.image, e) || m.image.compressed) continue;
                m.name = fs::relative(it->path(), top.path(), ec).generic_u8string();
                m.file_hash = h;
                tdo::AnalysisOptions mo;
                mo.scan_prologues = opt.scan_prologues != 0;
                size_t hinted = 0;
                if (auto hk = module_hints.find(h); hk != module_hints.end()) {
                    for (uint32_t off : hk->second) mo.extra_roots.push_back(m.image.image_base + off);
                    hinted = hk->second.size();
                }
                m.analysis = tdo::analyze(m.image, mo);
                if (hinted)
                    cx.info(fmt("Also translating %s (%zu blocks, %zu runtime hints)", m.name.c_str(), m.analysis.blocks.size(), hinted));
                else
                    cx.info(fmt("Also translating %s (%zu blocks)", m.name.c_str(), m.analysis.blocks.size()));
                modules.push_back(std::move(m));
            }
        }
    }
    // 5c. The Kanji font of Japanese consoles (/rom2/System/Graphics/Fonts/
    // Kanji16.4, a ROM in the console). Some Japanese discs carry a copy in
    // their System folder (Blue Forest Story, Sword & Sorcery); others rely on
    // the console's (Twinkle Knights quit with "theCCB is NULL" without it).
    // A copy found on a disc is kept in the converter's cache, and given to
    // later games that ask for it and don't have one.
    {
        auto mentions = [](const std::vector<uint8_t>& b) {
            static const char k[] = "kanji16";
            for (size_t i = 0; i + 7 <= b.size(); ++i) {
                size_t j = 0;
                while (j < 7 && std::tolower(b[i + j]) == k[j]) ++j;
                if (j == 7) return true;
            }
            return false;
        };
        bool wants = mentions(exe_bytes);
        for (const auto& m : modules) wants = wants || mentions(m.image.bytes);
        std::error_code ec;
        auto find_ci = [&](fs::path dir, std::initializer_list<const char*> parts) -> fs::path {
            for (const char* part : parts) {
                fs::path hit;
                for (auto& e : fs::directory_iterator(dir, ec)) if (ieq(e.path().filename().u8string(), part)) { hit = e.path(); break; }
                if (hit.empty()) return {};
                dir = hit;
            }
            return dir;
        };
        const fs::path on_disc = find_ci(data, {"System", "Graphics", "Fonts", "Kanji16.4"});
        fs::path cache;
        for (const fs::path& root : {fs::u8path(tdo::module_dir()) / "cache", fs::temp_directory_path(ec) / "3DOtoPC-cache"}) {
            if (root.empty()) continue;
            fs::create_directories(root / "fonts", ec);
            if (!ec) { cache = root / "fonts" / "Kanji16.4"; break; }
        }
        if (!on_disc.empty()) {
            if (!cache.empty() && !fs::exists(cache, ec)) {
                fs::copy_file(on_disc, cache, ec);
                if (!ec) cx.info("Kanji font found on this disc: kept for Japanese games that need it");
            }
        } else if (wants) {
            if (!cache.empty() && fs::exists(cache, ec)) {
                const fs::path dir = data / "System" / "Graphics" / "Fonts";
                fs::create_directories(dir, ec);
                fs::copy_file(cache, dir / "Kanji16.4", fs::copy_options::overwrite_existing, ec);
                cx.info(ec ? "Kanji font: could not copy it into the game (" + ec.message() + ")"
                           : "Kanji font: this game uses the Japanese console's font; copied from an earlier disc");
            } else {
                cx.info("Kanji font: this game uses the Japanese console's built-in font, which isn't on its disc. "
                        "Convert a Japanese disc that has one first (Blue Forest Story or Sword & Sorcery carry "
                        "System/Graphics/Fonts/Kanji16.4), then convert this game again, so its text can be drawn.");
            }
        }
    }
    tdo::EmitStats est;
    auto files = tdo::emit_cpp(img, a, eopt, (out / "src").u8string(), modules, &est);
    if (est.module_blocks)
        cx.info("Other programs: " + std::to_string(est.module_blocks) + " blocks, " + std::to_string(est.module_unique) +
                " different (shared code is compiled once)");
    cx.info(fmt("Generated %zu source files in src/", files.size()));

    fs::path runtime = (opt.runtime_dir && *opt.runtime_dir) ? fs::u8path(opt.runtime_dir)
                                                             : fs::u8path(tdo::module_dir()) / "runtime";
    if (!fs::exists(runtime / "CMakeLists.txt")) { cx.error("runtime sources not found at " + runtime.u8string()); return 5; }
    const std::string exe = sanitize(eopt.game_name);
    if (!opt.build) {
        write_game_cmake(out, exe, fs::absolute(runtime));
        cx.progress(TDO_STAGE_DONE, 1); cx.info("Project written (build skipped)."); return 0;
    }

    // 6. Configure + build locally
    cx.progress(TDO_STAGE_CONFIGURE, 0);
    tdo::Toolchain tc = tdo::detect_toolchain();
    if (!tc.found) { cx.error(tc.description); return 6; }
    cx.info("Toolchain: " + tc.description);
    const std::string cfg = opt.release ? "Release" : "Debug";
    const fs::path bdir = out / "build";
    std::string pre = tc.env_setup.empty() ? "" : "call \"" + tc.env_setup + "\" >nul && ";
    std::string conf = pre + "\"" + tc.cmake + "\" -S \"" + out.u8string() + "\" -B \"" + bdir.u8string() + "\"";
    if (!tc.generator.empty()) conf += " -G \"" + tc.generator + "\"";
    conf += " -DCMAKE_BUILD_TYPE=" + cfg;
    for (auto& arg : tc.configure_args) conf += " " + arg;
    auto echo = [&](const std::string& l) {
        // Ninja status lines ("[ 23% 23/100] Building CXX object ...") move the progress bar.
        int pct = 0, done = 0, total = 0;
        if (std::sscanf(l.c_str(), "[%d%% %d/%d]", &pct, &done, &total) == 3 && total > 0)
            cx.progress(TDO_STAGE_BUILD, float(done) / float(total));
        cx.info(l);
    };
#if defined(_WIN32)
    _putenv_s("NINJA_STATUS", "[%p %f/%t] ");
#else
    setenv("NINJA_STATUS", "[%p %f/%t] ", 1);
#endif
    // The runtime library from the cache (built once), so only the game compiles.
    // Written once, and only if it changed, so a re-conversion keeps the build
    // folder's compiled objects (see changed_file.h).
    const fs::path lib = prebuilt_runtime(fs::absolute(runtime), tc, cfg, pre, echo, cx);
    if (write_game_cmake(out, exe, fs::absolute(runtime), lib)) {
        std::error_code rm_ec;
        fs::remove(bdir / "CMakeCache.txt", rm_ec);   // the project changed shape: configure afresh
    }
    // Converted before its folder was moved or renamed: CMake refuses a build
    // folder made for another path.
    {
        std::ifstream f(bdir / "CMakeCache.txt");
        const std::string key = "CMAKE_HOME_DIRECTORY:INTERNAL=";
        for (std::string line; std::getline(f, line);) {
            if (line.rfind(key, 0) != 0) continue;
            while (!line.empty() && line.back() == '\r') line.pop_back();
            std::error_code eq_ec;
            const bool same = fs::equivalent(fs::u8path(line.substr(key.size())), out, eq_ec);
            f.close();
            if (!same || eq_ec) { std::error_code rm_ec; fs::remove_all(bdir, rm_ec); }
            break;
        }
    }
    if (tdo::run_command(conf, out.u8string(), echo) != 0) { cx.error("CMake configure failed"); return 7; }

    cx.progress(TDO_STAGE_BUILD, 0);
    // --parallel: all CPU cores, also with the Visual Studio generator (which
    // builds one file at a time otherwise; Ninja is parallel either way).
    std::string build = pre + "\"" + tc.cmake + "\" --build \"" + bdir.u8string() + "\" --config " + cfg + " --parallel";
    if (tdo::run_command(build, out.u8string(), echo) != 0) { cx.error("Build failed"); return 8; }
#if defined(_WIN32)
    if (!cover.rgba.empty()) {
        std::string ierr;
        if (tdo::set_exe_icon(out / (exe + ".exe"), cover, ierr)) cx.info("Icon: made from the cover");
        else cx.warn("Icon: " + ierr);
    }
#endif

    cx.progress(TDO_STAGE_DONE, 1);
    cx.info("Done: " + (out / exe).u8string() + (std::string(
#if defined(_WIN32)
        ".exe"
#else
        ""
#endif
    )) + " (run it from that folder; it reads data/)");
    return 0;
}

} // namespace

extern "C" {

TDO_API const char* tdo_version(void) { return "3DO to PC build " TDO_BUILD_ID; }
TDO_API const char* tdo_build_id(void) { return TDO_BUILD_ID; }

TDO_API int32_t tdo_unpack_disc(const char* packed_path, const char* dest_dir, char* image_buf, int32_t image_len,
                                tdo_log_cb log, void* user) {
    Ctx cx{log, nullptr, user};
    if (image_buf && image_len > 0) image_buf[0] = 0;
    if (!packed_path || !dest_dir) { cx.error("packed_path and dest_dir are required"); return 2; }
    try {
        const fs::path in = fs::u8path(packed_path);
        if (!tdo::is_packed_disc(in)) { cx.error("not a .chd, .zip, .7z or .rar file: " + in.u8string()); return 1; }
        tdo::UnpackedDisc d; std::string err;
        if (!d.open(in, err, [&](const std::string& m) { cx.info(m); }, fs::absolute(fs::u8path(dest_dir)), true)) {
            cx.error(err); return 2;
        }
        const std::string img = d.path().u8string();
        if (image_buf && image_len > 0) {
            const size_t n = std::min<size_t>(img.size(), size_t(image_len - 1));
            std::memcpy(image_buf, img.data(), n); image_buf[n] = 0;
        }
        return 0;
    } catch (const std::exception& e) { cx.error(std::string("internal error: ") + e.what()); return 2; }
}

TDO_API int32_t tdo_find_cover(const char* disc_path, const char* out_png, char* source_buf, int32_t source_len) {
    auto give = [&](const std::string& src) {
        if (source_buf && source_len > 0) {
            const size_t n = std::min<size_t>(src.size(), size_t(source_len - 1));
            std::memcpy(source_buf, src.data(), n); source_buf[n] = 0;
        }
    };
    give("");
    if (!disc_path || !out_png) return 2;
    try {
        fs::path input = fs::u8path(disc_path);
        tdo::Image img;
        std::vector<uint8_t> bytes;
        std::string src = tdo::find_user_cover(input, bytes, img);
        if (src.empty()) {
            std::vector<uint8_t> banner;
            std::error_code ec;
            if (fs::is_directory(input, ec)) {
                std::ifstream bf(input / "BannerScreen", std::ios::binary);
                banner.assign(std::istreambuf_iterator<char>(bf), std::istreambuf_iterator<char>());
            } else {
                tdo::UnpackedDisc unpacked;
                if (!unpack_if_packed(input, unpacked, Ctx{nullptr, nullptr, nullptr})) return 1;
                if (lower(input.extension().u8string()) == ".cue") {
                    fs::path img = cue_image(input);
                    if (!img.empty()) input = img;
                }
                tdo::OperaDisc disc; std::string err;
                if (disc.open(input.u8string(), err))
                    if (const tdo::OperaEntry* e = disc.find("BannerScreen")) disc.read_file(*e, banner, err);
            }
            if (!banner.empty() && tdo::decode_banner(banner, img)) src = "the disc";
        }
        if (src.empty()) return 1;
        if (!tdo::save_cover(img, fs::u8path(out_png))) return 2;
        give(src);
        return 0;
    } catch (...) { return 2; }
}

TDO_API int32_t tdo_inspect(const char* disc_path, tdo_log_cb log, void* user) {
    Ctx cx{log, nullptr, user};
    fs::path input = fs::u8path(disc_path ? disc_path : "");
    tdo::UnpackedDisc unpacked;
    if (!unpack_if_packed(input, unpacked, cx)) return 2;
    if (lower(input.extension().u8string()) == ".cue") {
        fs::path img = cue_image(input);
        if (!img.empty()) input = img;
    }
    tdo::OperaDisc disc; std::string err;
    if (!disc.open(input.u8string(), err)) { cx.error(err); return 2; }
    const auto& v = disc.volume();
    cx.info(fmt("Label: %s", v.label.c_str()));
    cx.info(fmt("Volume id %08X, %u blocks of %u bytes", v.volume_id, v.block_count, v.block_size));
    for (auto& e : disc.entries())
        cx.info(fmt("%s %-4.4s %10u  %s", e.is_dir ? "d" : "-", e.type, e.byte_count, e.path.c_str()));
    if (const auto* lm = disc.find("LaunchMe")) {
        std::vector<uint8_t> bytes; tdort::AifImage img;
        if (disc.read_file(*lm, bytes, err) && tdort::parse_aif(bytes, img, err))
            cx.info(fmt("LaunchMe: base=%08X entry=%08X size=%u", img.image_base, img.entry, img.load_size()));
        else cx.warn("LaunchMe: " + err);
    }
    return 0;
}

// Another disc of a multi-disc game: its files go to dest_dir (data_disc2, ...),
// where the runtime finds them when the game asks for a file on that disc.
TDO_API int32_t tdo_extract_disc(const char* disc_path, const char* dest_dir, tdo_log_cb log, void* user) {
    Ctx cx{log, nullptr, user};
    if (!disc_path || !dest_dir) { cx.error("disc_path and dest_dir are required"); return 1; }
    try {
        std::error_code ec;
        fs::path input = fs::u8path(disc_path);
        const fs::path dest = fs::absolute(fs::u8path(dest_dir));
        if (fs::is_directory(input, ec) && fs::exists(dest, ec) && fs::equivalent(input, dest, ec)) {
            cx.info("Reusing the disc files already in " + dest.u8string());
            return 0;
        }
        ec.clear();
        fs::remove_all(dest, ec);
        fs::create_directories(dest, ec);
        tdo::UnpackedDisc unpacked;   // next to dest, deleted afterwards
        if (!unpack_if_packed(input, unpacked, cx, dest.parent_path())) return 2;
        if (fs::is_directory(input, ec)) {
            // the folder holding a LaunchMe, here or one level down; else the folder itself
            fs::path root = input;
            auto has_launch = [&](const fs::path& d) {
                for (auto& de : fs::directory_iterator(d, ec))
                    if (de.is_regular_file(ec) && ieq(de.path().filename().u8string(), "LaunchMe")) return true;
                return false;
            };
            if (!has_launch(input))
                for (auto& de : fs::directory_iterator(input, ec))
                    if (de.is_directory(ec) && has_launch(de.path())) { root = de.path(); break; }
            fs::copy(root, dest, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
            if (ec) { cx.error("copying disc files failed: " + ec.message()); return 3; }
            cx.info("Copied " + root.u8string() + " to " + dest.u8string());
            return 0;
        }
        if (lower(input.extension().u8string()) == ".cue") {
            fs::path img = cue_image(input);
            if (img.empty()) { cx.error("no FILE entry in cue sheet " + input.u8string()); return 2; }
            input = img;
        }
        tdo::OperaDisc disc; std::string err;
        if (!disc.open(input.u8string(), err)) { cx.error(err); return 2; }
        cx.info(fmt("Volume \"%s\": %zu entries", disc.volume().label.c_str(), disc.entries().size()));
        if (!disc.extract_all(dest.u8string(), err, nullptr)) { cx.error(err); return 3; }
        cx.info("Extracted to " + dest.u8string());
        return 0;
    } catch (const std::exception& e) { cx.error(std::string("internal error: ") + e.what()); return 99; }
}

TDO_API int32_t tdo_convert(const tdo_convert_options* opts, tdo_log_cb log, tdo_progress_cb progress, void* user) {
    Ctx cx{log, progress, user};
    if (!opts) { cx.error("no options"); return 1; }
    try { return convert(*opts, cx); }
    catch (const std::exception& e) { cx.error(std::string("internal error: ") + e.what()); return 99; }
}

TDO_API int32_t tdo_detect_toolchain(char* buf, int32_t len) {
    tdo::Toolchain t = tdo::detect_toolchain();
    if (buf && len > 0) { std::strncpy(buf, t.description.c_str(), size_t(len - 1)); buf[len - 1] = 0; }
    return t.found ? 0 : 1;
}

} // extern "C"
