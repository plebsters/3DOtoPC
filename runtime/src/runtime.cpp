// runtime.cpp - hybrid dispatcher: recompiled blocks first, interpreter fallback.
#include "tdort/runtime.h"
#include "tdort/arm_exec.h"
#include "tdort/arm_timing.h"
#include "tdort/aif.h"
#include "tdort/gfx.h"
#include "tdort/audio.h"
#include "tdort/platform.h"
#include "hle_os.h"
#include "hd_textures.h"
#include <algorithm>
#include <chrono>
#include <cstring>
#include <cctype>
#include <deque>
#include <filesystem>
#include <cstdarg>
#include <fstream>
#include <iterator>

namespace tdort {

static Runtime* g_rt = nullptr;   // for the on_swi / on_undefined hooks
static constexpr uint64_t kHistoryCalls = 3000;  // OS calls always logged at start-up

bool on_swi(Cpu* c, uint32_t comment, uint32_t pc) { return c->rt->handle_swi(comment, pc); }

void on_undefined(Cpu* c, uint32_t insn, uint32_t pc) {
    c->rt->log("undefined/coprocessor instruction %08X at %08X (treated as NOP)", insn, pc);
}

// TDORT_WRITE_WATCH (memory.h): one log line per guest store into the range.
void Memory::watch_store(uint32_t addr, uint32_t v, int size, uint32_t pc) {
    if (addr < watch_lo || addr >= watch_hi || ++watch_hits > 4000) return;
    if (g_rt) g_rt->log("store %08X <- %0*X (%d byte%s) at pc %08X, lr %08X, frame %u", addr, size * 2, v, size,
                        size > 1 ? "s" : "", pc, g_rt->cpu.r[14], g_rt->frames_watch());
}

Runtime::Runtime(RuntimeConfig config) : cfg(std::move(config)) {
    g_rt = this;
    cpu.mem = &mem;
    // game.cfg beside the game's data folder: settings the converter wrote for
    // this disc, one "key=value" a line. display=pal: a PAL disc, so the game
    // runs at 50 fields a second and is told it is on a PAL console.
    // TDORT_PAL=0/1 overrides it.
    {
        const std::filesystem::path p = std::filesystem::u8path(cfg.data_dir).parent_path() / "game.cfg";
        std::ifstream gc(p);
        std::string line;
        while (gc && std::getline(gc, line)) {
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
            if (line == "display=pal") cfg.refresh_hz = 50;
        }
        if (const char* e = std::getenv("TDORT_PAL")) cfg.refresh_hz = std::atoi(e) ? 50 : 60;
    }
    if (const char* w = std::getenv("TDORT_WRITE_WATCH")) {
        char* end = nullptr;
        const uint32_t a = uint32_t(std::strtoul(w, &end, 16));
        const uint32_t n = (end && *end == ',') ? uint32_t(std::strtoul(end + 1, nullptr, 16)) : 4;
        if (a < kRamEnd && n) {
            mem.watch_lo = a; mem.watch_hi = std::min<uint32_t>(kRamEnd, a + n);
            for (uint32_t g = a >> kGranuleShift; g <= (mem.watch_hi - 1) >> kGranuleShift; ++g)
                if (!mem.code_granule[g]) mem.code_granule[g] = 2;
        }
    }
    cpu.rt = this;
    gfx = std::make_unique<Gfx>(mem);
    audio = std::make_unique<Audio>(mem);
    logf_ = std::fopen("tdort.log", cfg.rebooted ? "a" : "w");
    // Hardware registers (Madam/Clio, ROM): log the first accesses to each
    // address so missing hardware shows up in the log, then read as 0.
    mem.io_user = this;
    mem.io_read = [](void* u, uint32_t addr, int size) -> uint32_t {
        auto* rt = static_cast<Runtime*>(u);
        if (rt->io_seen_.size() < 64 && rt->io_seen_.insert(addr).second)
            rt->log("hardware read %08X (size %d) at pc %08X: not emulated, returns 0", addr, size, rt->cpu.r[15]);
        return 0;
    };
    mem.io_write = [](void* u, uint32_t addr, uint32_t val, int size) {
        auto* rt = static_cast<Runtime*>(u);
        if (rt->io_seen_.size() < 64 && rt->io_seen_.insert(addr | 1).second)
            rt->log("hardware write %08X = %08X (size %d) at pc %08X: ignored", addr, val, size, rt->cpu.r[15]);
    };
    // OS structures live at the top of DRAM; the game's stack sits just below.
    hle_heap_ = kHleHeapBase;
    hle_heap_end_ = kDramSize;
}

Runtime::~Runtime() {
    if (!interp_hits_.empty() || !module_hits_.empty()) {
        // Feed these back to the converter (--hints) to recompile them next time.
        // The main program's as addresses; the programs it loads as
        // "m <file hash> <offset>" (a converter from before 2026-12-19 reads
        // only the first kind and skips the rest).
        if (FILE* f = std::fopen(cfg.hints_out.c_str(), "w")) {
            for (uint32_t a : interp_hits_) std::fprintf(f, "%08X\n", a);
            for (auto& [hash, offs] : module_hits_)
                for (uint32_t o : offs) std::fprintf(f, "m %s %08X\n", hash.c_str(), o);
            std::fclose(f);
        }
    }
    {   // the most-called OS functions: a spinning game shows up here
        std::vector<std::pair<uint64_t, std::string>> top;
        for (auto& kv : swis_) if (kv.second.calls) top.push_back({kv.second.calls, kv.second.name});
        for (auto& t : traps_) if (t.calls) top.push_back({t.calls, t.name});
        std::sort(top.rbegin(), top.rend());
        std::string line;
        for (size_t i = 0; i < top.size() && i < 8; ++i) line += " " + top[i].second + "=" + std::to_string(top[i].first);
        log("most called:%s", line.c_str());
    }
    log("stats: recomp=%llu interp=%llu hle=%llu invalidations=%llu",
        (unsigned long long)stats.recomp_blocks, (unsigned long long)stats.interp_blocks,
        (unsigned long long)stats.hle_calls, (unsigned long long)stats.invalidations);
    if (logf_) std::fclose(logf_);
    if (g_rt == this) g_rt = nullptr;
}

void Runtime::log(const char* fmt, ...) {
    char small[1024];
    std::vector<char> big;
    const char* buf = small;
    va_list ap; va_start(ap, fmt);
    va_list ap2; va_copy(ap2, ap);
    const int n = std::vsnprintf(small, sizeof small, fmt, ap);
    va_end(ap);
    if (n >= int(sizeof small)) {          // long lines (task status) are written whole
        big.resize(size_t(n) + 1);
        std::vsnprintf(big.data(), big.size(), fmt, ap2);
        buf = big.data();
    }
    va_end(ap2);
    {   // remember problems for the diagnosis report
        static const char* keys[] = {"not found", "out of memory", "unimplemented", "not supported", "failed", "HLE stub", "refused"};
        for (const char* k : keys) {
            if (!std::strstr(buf, k)) continue;
            std::string key(buf);
            if (key.size() > 160) key.resize(160);
            auto it = problems.find(key);
            if (it != problems.end()) ++it->second.first;
            else if (problems.size() < 60) problems[key] = {1u, frames_};
            break;
        }
    }
    // A game polling in a loop can repeat one line millions of times: show the
    // first few, then only a running count.
    static std::string last;
    static uint64_t repeats = 0;
    auto emit = [this](const char* line) {
        std::fprintf(stderr, "[tdort] %s\n", line);
        if (logf_) { std::fprintf(logf_, "%s\n", line); std::fflush(logf_); }
    };
    if (last == buf) {
        ++repeats;
        if (repeats <= 3) emit(buf);
        else if ((repeats & (repeats - 1)) == 0) {   // 4, 8, 16, ... 
            char note[96];
            std::snprintf(note, sizeof note, "  (previous line repeated %llu times so far)", (unsigned long long)repeats);
            emit(note);
        }
        return;
    }
    if (repeats > 3) {
        char note[96];
        std::snprintf(note, sizeof note, "  (previous line repeated %llu times in total)", (unsigned long long)repeats);
        emit(note);
    }
    last = buf; repeats = 0;
    emit(buf);
}

// ---- patches.cfg: patches and cheats for one game -------------------------
// A text file next to the game (beside its data folder). Each [section] is one
// patch or cheat:
//   [Infinite lives]
//   on=1                       0: kept in the file but not used
//   frame=600                  from this frame on (default 1: once the game has started)
//   every=1                    write it again every frame (a cheat holding a value)
//   expect=0012AB40 E3A00003   bytes (hex) that must be at that address first; if not,
//                              the whole patch is left out (a patch for another release)
//   write=0012AB40 E3A00009    bytes to write there
// Code that is patched runs through the interpreter where the translation no
// longer matches (writes into code are noticed as for any self-changing code).
void Runtime::load_patches() {
    const std::filesystem::path p = std::filesystem::u8path(cfg.data_dir).parent_path() / "patches.cfg";
    std::ifstream f(p);
    if (!f) return;
    auto hex_bytes = [](const std::string& s, std::vector<uint8_t>& out) {
        out.clear();
        std::string digits;
        for (char ch : s) if (std::isxdigit(static_cast<unsigned char>(ch))) digits += ch;
        if (digits.size() % 2) return false;
        for (size_t i = 0; i < digits.size(); i += 2) out.push_back(uint8_t(std::stoul(digits.substr(i, 2), nullptr, 16)));
        return !out.empty();
    };
    std::string line;
    while (std::getline(f, line)) {
        if (const size_t hash = line.find('#'); hash != std::string::npos) line.erase(hash);
        while (!line.empty() && std::isspace(static_cast<unsigned char>(line.back()))) line.pop_back();
        size_t start = 0;
        while (start < line.size() && std::isspace(static_cast<unsigned char>(line[start]))) ++start;
        line.erase(0, start);
        if (line.empty()) continue;
        if (line.front() == '[' && line.back() == ']') { patches_.push_back({}); patches_.back().name = line.substr(1, line.size() - 2); continue; }
        if (patches_.empty()) patches_.push_back({});
        GamePatch& g = patches_.back();
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = line.substr(0, eq), val = line.substr(eq + 1);
        if (key == "on") g.on = std::atoi(val.c_str()) != 0;
        else if (key == "every") g.every = std::atoi(val.c_str()) != 0;
        else if (key == "fps60") g.fps60 = std::atoi(val.c_str()) != 0;
        else if (key == "boost") g.boost = std::clamp(std::atof(val.c_str()), 1.0, 16.0);
        else if (key == "frame") g.from_frame = uint32_t(std::strtoul(val.c_str(), nullptr, 10));
        else if (key == "write" || key == "expect") {
            char* end = nullptr;
            const uint32_t addr = uint32_t(std::strtoul(val.c_str(), &end, 16));
            std::vector<uint8_t> b;
            if (!end || !hex_bytes(end, b)) { log("patches.cfg: can't read \"%s\"", line.c_str()); continue; }
            if (g.writes.empty() || g.writes.back().addr != addr || !g.writes.back().bytes.empty()) g.writes.push_back({addr, {}, {}});
            (key == "write" ? g.writes.back().bytes : g.writes.back().expect) = b;
        }
    }
    for (auto& g : patches_) {
        // A 60 fps patch is undone by writing its expected bytes back: every
        // write needs them.
        if (g.fps60)
            for (auto& w : g.writes)
                if (w.expect.size() < w.bytes.size()) { log("patches.cfg: [%s] left out: a 60 fps patch needs expect= for each write", g.name.c_str()); g.refused = true; break; }
        log("patches.cfg: [%s] %s, %zu write(s)%s", g.name.c_str(), g.fps60 ? "60 fps switch" : g.on ? "on" : "off", g.writes.size(), g.every ? ", every frame" : "");
    }
}

bool Runtime::has_fps60_patch() const {
    for (auto& g : patches_) if (g.fps60 && g.on && !g.refused) return true;
    return false;
}

// boost= in a 60 fps section: how much faster the console runs with the switch
// on. Killing Time needs no code change for 60 fps (it waits one refresh a
// picture and moves by elapsed time), only more speed: at x4 it drew 30
// pictures a second, at x6 60. TDORT_OLD_FPS60_BOOST=1: always x4.
double Runtime::fps60_boost() const {
    static const bool old = std::getenv("TDORT_OLD_FPS60_BOOST") != nullptr;
    double b = 0;
    if (!old) for (auto& g : patches_) if (g.fps60 && g.on && !g.refused) b = std::max(b, g.boost);
    return b > 0 ? b : 4.0;
}

void Runtime::apply_patches() {
    for (auto& g : patches_) {
        // A 60 fps patch follows the switch by what is in memory (a save state
        // may bring either version of the code): on, it is written where the
        // game's own bytes are; off, the game's bytes go back where it is.
        // Code loaded later is patched once it is there.
        if (g.fps60) {
            if (!g.on || g.refused || frames_ < g.from_frame) continue;
            // A section with no writes (Killing Time: only boost=) has nothing
            // to apply or undo; checked, it read as patched and logged "undone"
            // every frame while the switch was off.
            if (g.writes.empty()) continue;
            bool patched = true, original = true;
            for (auto& w : g.writes) {
                if (w.bytes.empty()) continue;
                if (uint64_t(w.addr) + w.bytes.size() > kRamEnd) { patched = original = false; break; }
                patched = patched && std::memcmp(&mem.ram[w.addr], w.bytes.data(), w.bytes.size()) == 0;
                original = original && std::memcmp(&mem.ram[w.addr], w.expect.data(), w.bytes.size()) == 0;
            }
            if (fps60_on && !patched && original) {
                for (auto& w : g.writes) if (!w.bytes.empty()) mem.write_block(w.addr, w.bytes.data(), uint32_t(w.bytes.size()));
                log("patches.cfg: [%s] applied at frame %u", g.name.c_str(), frames_);
            } else if (!fps60_on && patched) {
                for (auto& w : g.writes) if (!w.bytes.empty()) mem.write_block(w.addr, w.expect.data(), uint32_t(w.bytes.size()));
                log("patches.cfg: [%s] undone at frame %u", g.name.c_str(), frames_);
            } else if (fps60_on && !patched && !original && !g.applied) {
                log("patches.cfg: [%s] not applied yet: the bytes at %08X are not the expected ones (another release, or not loaded yet)", g.name.c_str(), g.writes.front().addr);
                g.applied = true;             // said once
            }
            continue;
        }
        if (!g.on || g.refused || frames_ < g.from_frame || (g.applied && !g.every)) continue;
        if (!g.applied) {
            for (auto& w : g.writes) {
                const uint64_t end = uint64_t(w.addr) + std::max(w.expect.size(), w.bytes.size());
                bool ok = end <= kRamEnd;
                if (ok && !w.expect.empty()) ok = std::memcmp(&mem.ram[w.addr], w.expect.data(), w.expect.size()) == 0;
                if (!ok) {
                    log("patches.cfg: [%s] left out: the bytes at %08X are not the expected ones (another release?)", g.name.c_str(), w.addr);
                    g.refused = true;
                    break;
                }
            }
            if (g.refused) continue;
            log("patches.cfg: [%s] applied at frame %u", g.name.c_str(), frames_);
            g.applied = true;
        }
        for (auto& w : g.writes)
            if (!w.bytes.empty()) mem.write_block(w.addr, w.bytes.data(), uint32_t(w.bytes.size()));
    }
}

bool Runtime::load_game(std::string& err) {
    std::string path = cfg.data_dir + "/" + cfg.launch_me;
    // The disc's file system ignores case: some discs call it "Launchme".
    {
        std::error_code ec;
        if (!std::filesystem::exists(path, ec))
            for (const auto& e : std::filesystem::directory_iterator(cfg.data_dir, ec)) {
                const std::string n = e.path().filename().string();
                if (n.size() == cfg.launch_me.size() &&
                    std::equal(n.begin(), n.end(), cfg.launch_me.begin(), [](char a, char b) {
                        return std::tolower((unsigned char)a) == std::tolower((unsigned char)b); })) {
                    path = e.path().string();
                    break;
                }
            }
    }
    std::ifstream f(path, std::ios::binary);
    if (!f) { err = "cannot open " + path; return false; }
    std::vector<uint8_t> file((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    AifImage img;
    if (!parse_aif(file, img, err)) return false;
    if (img.end() > kStackTop - kStackSize) { err = "image does not fit in DRAM"; return false; }

    mem.write_block(img.image_base, img.bytes.data(), img.load_size());
    entry_ = img.entry;
    {
        auto w = [&](uint32_t off) { return load_be32(&img.bytes[off]); };
        log("AIF: file=%u ro=%u rw=%u debug=%u zi=%u mode=%u%s%s%s", img.file_size, img.ro_size, img.rw_size,
            img.debug_size, img.zi_size, img.address_mode, img.compressed ? " compressed" : "",
            img.self_relocating ? " self-relocating" : "", img.zero_init_code ? " zero-init-code" : "");
        log("AIF header: %08X %08X %08X %08X %08X | +40: %08X", w(0), w(4), w(8), w(12), w(16), w(0x40));
        if (img.load_size() > 0x100)
            log("3DO header (+80): %08X %08X %08X %08X %08X %08X %08X %08X", w(0x80), w(0x84), w(0x88), w(0x8C),
                w(0x90), w(0x94), w(0x98), w(0x9C));
    }
    image_lo_ = img.image_base;
    image_hi_ = img.image_base + img.load_size();
    main_code_end = img.image_base == 0 ? img.ro_size : 0;

    const std::string hash = fnv1a64_hex(img.bytes);
    recomp_enabled_ = !cfg.interp_only;
    if (recomp_enabled_ && hash != tdort_image_hash) {
        log("LaunchMe hash %s does not match recompiled code (%s): interpreter only",
            hash.c_str(), tdort_image_hash);
        recomp_enabled_ = false;
    }
    if (recomp_enabled_) install_recompiled();
    load_patches();
    hd_ = std::make_unique<HdTextures>();
    hd_->set_folder(std::filesystem::u8path(cfg.data_dir).parent_path().u8string());
    if (hd_->has_pack() || hd_->dumping()) {
        gfx->set_hd(hd_.get());
        log("HD textures: %s%s", hd_->has_pack() ? "a pack is in textures\\" : "no pack",
            hd_->dumping() ? ", dumping new pictures to textures\\dump\\" : "");
    }

    os = std::make_unique<Portfolio>(*this, img);   // sets r5/r6/r7, sp, sl
    if (const char* dump = std::getenv("TDORT_DUMP_API")) dump_api(dump);

    // The AIF zero-init routine starts with a "debug initialisation" instruction
    // at +0x40; when it is a SWI it only notifies a debugger, so it must not
    // change any register.
    const uint32_t dbg_insn = load_be32(&img.bytes[0x40]);
    if ((dbg_insn & 0x0F000000u) == 0x0F000000u && !swis_.count(dbg_insn & 0xFFFFFF))
        register_swi(dbg_insn & 0xFFFFFF, "AIF debug init (ignored)", [](Cpu*) {});

    // The same debug-init SWI (0x10A) heads programs a game loads later.
    if (!swis_.count(0x10A)) register_swi(0x10A, "AIF debug init (ignored)", [](Cpu*) {});
    // SWIs 0x100-0x1FF belong to the debugger folio. On a retail console it
    // isn't installed and the OS hands them to the ROM, which ignores them and
    // leaves the registers alone (Madden uses 0x103/0x104 around its cel drawing).
    for (uint32_t n = 0x100; n < 0x200; ++n)
        if (!swis_.count(n)) register_swi(n, "debugger SWI (ignored)", [](Cpu*) {});
    // SWI 0x10: the C library's start-up asks for its environment (command
    // line, memory limit); answering 0 lets it use its defaults.
    if (!swis_.count(0x10)) register_swi(0x10, "GetEnv (defaults)", [this](Cpu*) { cpu.r[0] = 0; });

    // The AIF header word at +0x10 is the program-exit instruction (a SWI).
    const uint32_t exit_insn = load_be32(&img.bytes[0x10]);
    if ((exit_insn & 0x0F000000u) == 0x0F000000u && !swis_.count(exit_insn & 0xFFFFFF))
        register_swi(exit_insn & 0xFFFFFF, "AIF exit", [this](Cpu*) { os->exit_current("AIF exit"); });

    // Entry state: start at the AIF header so its own init code runs.
    cpu.r[14] = register_trap("exit", [](Cpu* c) { c->halted = true; });
    cpu.r[15] = img.image_base;
    log("loaded %s: base=%08X entry=%08X size=%u zi=%u recompiled=%s blocks=%u",
        path.c_str(), img.image_base, img.entry, img.load_size(), img.zi_size,
        recomp_enabled_ ? "yes" : "no", recomp_enabled_ ? tdort_recomp_count : 0u);
    return true;
}

void Runtime::install_recompiled() {
    lookup_.assign(kRamEnd / 4, -1);
    for (uint32_t i = 0; i < tdort_recomp_count; ++i) {
        const RecompEntry& e = tdort_recomp_table[i];
        if (e.guest_addr >= kRamEnd || (e.guest_addr & 3)) continue;
        lookup_[e.guest_addr >> 2] = int32_t(i);
        for (uint32_t a = e.guest_addr; a < e.guest_addr + e.byte_len; a += 1u << kGranuleShift)
            mem.code_granule[a >> kGranuleShift] = 1;
        mem.code_granule[(e.guest_addr + e.byte_len - 1) >> kGranuleShift] = 1;
    }
}

// ---- translated programs loaded at run time --------------------------------

bool Runtime::map_module(const std::string& file_hash, uint32_t base, uint32_t size, uint32_t entry_pc, const std::string& name) {
    if (!recomp_enabled_) return false;
    for (uint32_t i = 0; i < tdort_module_count; ++i) {
        const ModuleInfo& mi = tdort_modules[i];
        if (!mi.entries || file_hash != mi.file_hash) continue;
        unmap_modules(base, base + size);            // whatever was mapped there before is gone
        LoadedModule m;
        m.info = &mi; m.base = base; m.size = size; m.entry_pc = entry_pc; m.name = name;
        modules_.push_back(std::move(m));
        return true;
    }
    return false;
}

void Runtime::unmap_modules(uint32_t lo, uint32_t hi) {
    for (size_t i = 0; i < modules_.size();) {
        LoadedModule& m = modules_[i];
        if (m.base < hi && lo < m.base + m.size) {
            if (m.active)
                for (uint32_t g = m.base >> kGranuleShift; g <= (m.base + m.size - 1) >> kGranuleShift && g < kGranuleCount; ++g)
                    mem.code_granule[g] = 0;
            modules_.erase(modules_.begin() + long(i));
        } else ++i;
    }
}

// At its entry point the program has relocated itself: each translated block
// whose instruction words match the program in memory is mapped; the rest
// (code the relocation changed, or data the analysis took for code) stays
// interpreted.
void Runtime::activate_module(LoadedModule& m) {
    m.active = true;
    m.lookup.assign((m.size + 3) / 4, -1);
    uint32_t ok = 0;
    for (uint32_t k = 0; k < m.info->count; ++k) {
        const ModuleEntry& e = m.info->entries[k];
        if (!e.fn || e.offset + e.byte_len > m.size || m.base + e.offset + e.byte_len > kRamEnd) continue;
        uint32_t h = 2166136261u;
        for (uint32_t q = 0; q < e.byte_len; ++q) { h ^= mem.ram[m.base + e.offset + q]; h *= 16777619u; }
        if (h != e.check) continue;
        m.lookup[e.offset >> 2] = int32_t(k);
        ++ok;
    }
    // From now on, writes over this code invalidate it as for the main program.
    for (uint32_t g = m.base >> kGranuleShift; g <= (m.base + m.size - 1) >> kGranuleShift && g < kGranuleCount; ++g) {
        mem.code_granule[g] = 1;
        mem.granule_dirty[g] = 0;
    }
    log("program \"%s\": %u of %u translated blocks match and run natively (loaded at %08X)", m.name.c_str(), ok, m.info->count, m.base);
}

bool Runtime::run_module_block(uint32_t pc) {
    for (LoadedModule& m : modules_) {
        if (pc < m.base || pc >= m.base + m.size) continue;
        if (!m.active) {
            if (pc != m.entry_pc) return false;      // still relocating itself
            activate_module(m);
        }
        const int32_t idx = m.lookup[(pc - m.base) >> 2];
        if (idx < 0) return false;
        const ModuleEntry& e = m.info->entries[idx];
        const uint32_t a = m.base + e.offset;
        for (uint32_t g = a >> kGranuleShift; g <= (a + e.byte_len - 1) >> kGranuleShift; ++g)
            if (mem.granule_dirty[g]) {
                m.lookup[(pc - m.base) >> 2] = -1;
                ++stats.invalidations;
                return false;
            }
        cpu.mod_base = m.base;
        cpu.blk_base = a;
        e.fn(&cpu);
        ++stats.recomp_blocks;
        return true;
    }
    return false;
}

bool Runtime::block_valid(uint32_t idx) const {
    const RecompEntry& e = tdort_recomp_table[idx];
    uint32_t g0 = e.guest_addr >> kGranuleShift, g1 = (e.guest_addr + e.byte_len - 1) >> kGranuleShift;
    for (uint32_t g = g0; g <= g1; ++g) if (mem.granule_dirty[g]) return false;
    return true;
}

// Interpret one basic block (until control flow changes or 64 instructions).
void Runtime::interp_block() {
    uint32_t pc = cpu.r[15];
    if (pc >= image_lo_ && pc < image_hi_) interp_hits_.insert(pc);
    else if (!modules_.empty()) {
        // A program loaded at run time: code its conversion missed (reached
        // only through a pointer the analysis couldn't follow) is noted so the
        // next conversion translates it. Not while it is still relocating
        // itself (not active), when its words don't match the file yet.
        // TDORT_OLD_NO_MODULE_HINTS=1: not noted.
        static const bool old_mh = std::getenv("TDORT_OLD_NO_MODULE_HINTS") != nullptr;
        if (!old_mh)
            for (const LoadedModule& m : modules_)
                if (m.active && pc >= m.base && pc < m.base + m.size) {
                    if (module_hits_.size() < 64 && module_hits_[m.info->file_hash].size() < 65536)
                        module_hits_[m.info->file_hash].insert(pc - m.base);
                    break;
                }
    }
    for (int n = 0; n < 64 && !cpu.halted; ++n) {
        uint32_t insn = mem_r32(&cpu, pc);
        // A run of all-zero words is almost never real code: the game jumped
        // into memory that was never loaded (or was freed).
        if (insn == 0) {
            if (++zero_run_ >= 16) { crash("executing zeroed memory (jumped to unloaded or freed memory)", pc); return; }
        } else zero_run_ = 0;
        cpu.cycles += !cpu.real_timing ? 1u
                    : arm_clocks(cond_pass(&cpu, cond_of(insn)) ? arm_cost(insn) : arm_cost_skipped(), cpu.n_clocks);
        if (exec(&cpu, insn, pc)) return;
        pc += 4;
        cpu.r[15] = pc;
        if (pc >= kTrapBase && pc < kTrapBase + kTrapSize) return;
    }
}

void Runtime::run_for(uint64_t budget) {
    const uint64_t stop = cpu.cycles + budget;
    while (cpu.cycles < stop && !cpu.halted && !vblank_wait_) {
        const uint32_t pc = cpu.r[15];
        if (pc >= kTrapBase && pc < kTrapBase + kTrapSize) { handle_trap(pc); continue; }
        ring_[ring_pos_++ & 63] = pc;
        // TDORT_BREAK=<hex pc>: log the registers whenever a block starts there
        // (with --interp, at any instruction boundary the interpreter loop sees).
        // TDORT_BREAK may list several addresses: "2C25C,2C27C".
        static const std::vector<uint32_t> brks = [] {
            std::vector<uint32_t> v;
            if (const char* b = std::getenv("TDORT_BREAK"))
                for (const char* q = b; *q;) { char* e; v.push_back(uint32_t(std::strtoul(q, &e, 16))); q = *e ? e + 1 : e; }
            return v;
        }();
        const uint32_t brk = (!brks.empty() && std::find(brks.begin(), brks.end(), pc) != brks.end()) ? pc : 0u;
        if (brk)
            log("break %08X (frame %u, clock %llu): r0-r7 %08X %08X %08X %08X %08X %08X %08X %08X r8-r14 %08X %08X %08X %08X %08X %08X %08X", pc, frames_, (unsigned long long)cpu.cycles,
                cpu.r[0], cpu.r[1], cpu.r[2], cpu.r[3], cpu.r[4], cpu.r[5], cpu.r[6], cpu.r[7],
                cpu.r[8], cpu.r[9], cpu.r[10], cpu.r[11], cpu.r[12], cpu.r[13], cpu.r[14]);
        // TDORT_BREAK_DUMP=<hex address>: also log 32 words there at the break
        // (or "r<n>": at the address in that register)
        static const char* brk_dump_s = std::getenv("TDORT_BREAK_DUMP");
        static const uint32_t brk_dump_fixed = brk_dump_s && brk_dump_s[0] != 'r' ? uint32_t(std::strtoul(brk_dump_s, nullptr, 16)) : 0u;
        const uint32_t brk_dump = brk_dump_s && brk_dump_s[0] == 'r' ? (cpu.r[std::atoi(brk_dump_s + 1) & 15] & ~3u) : brk_dump_fixed;
        if (brk && brk_dump && brk_dump + 128 <= kRamEnd)
            for (uint32_t k = 0; k < 32; k += 8)
                log("      [%08X] %08X %08X %08X %08X %08X %08X %08X %08X", brk_dump + k * 4,
                    load_be32(&mem.ram[brk_dump + k * 4]), load_be32(&mem.ram[brk_dump + k * 4 + 4]), load_be32(&mem.ram[brk_dump + k * 4 + 8]),
                    load_be32(&mem.ram[brk_dump + k * 4 + 12]), load_be32(&mem.ram[brk_dump + k * 4 + 16]), load_be32(&mem.ram[brk_dump + k * 4 + 20]),
                    load_be32(&mem.ram[brk_dump + k * 4 + 24]), load_be32(&mem.ram[brk_dump + k * 4 + 28]));
        if (brk && pc == brk && cpu.r[13] + 32 <= kRamEnd)
            log("      [sp] %08X %08X %08X %08X %08X %08X %08X %08X", load_be32(&mem.ram[cpu.r[13]]), load_be32(&mem.ram[cpu.r[13] + 4]),
                load_be32(&mem.ram[cpu.r[13] + 8]), load_be32(&mem.ram[cpu.r[13] + 12]), load_be32(&mem.ram[cpu.r[13] + 16]),
                load_be32(&mem.ram[cpu.r[13] + 20]), load_be32(&mem.ram[cpu.r[13] + 24]), load_be32(&mem.ram[cpu.r[13] + 28]));
        if (os && os->mt) os->preempt();     // may switch to another task
        if (cpu.r[15] != pc) continue;
        if (!check_pc(pc)) break;
        if (recomp_enabled_ && !modules_.empty() && lookup_[pc >> 2] < 0 && run_module_block(pc)) continue;
        if (recomp_enabled_ && pc < kRamEnd) {
            int32_t idx = lookup_[pc >> 2];
            if (idx >= 0) {
                if (block_valid(uint32_t(idx))) {
                    tdort_recomp_table[idx].fn(&cpu);
                    ++stats.recomp_blocks;
                    continue;
                }
                lookup_[pc >> 2] = -1;   // overwritten: fall back permanently
                ++stats.invalidations;
                {   // who wrote over it
                    const RecompEntry& e = tdort_recomp_table[idx];
                    uint32_t by = 0; const char* call = nullptr;
                    for (uint32_t g = e.guest_addr >> kGranuleShift; g <= (e.guest_addr + e.byte_len - 1) >> kGranuleShift; ++g)
                        if (mem.granule_dirty[g]) { by = mem.dirty_by[g]; call = mem.dirty_call[g]; break; }
                    if (by == 0xFFFFFFFFu) log("recompiled block %08X invalidated by a write from the OS (%s); interpreting", pc, call ? call : "start-up or a device");
                    else log("recompiled block %08X invalidated by a write from game code near %08X; interpreting", pc, by);
                }
            }
        }
        interp_block();
        ++stats.interp_blocks;
    }
    vblank_wait_ = false;
}

// Catches jumps to places code can never legitimately be, before the CPU
// slides through memory and the evidence is gone.
bool Runtime::check_pc(uint32_t pc) {
    if (!entered_ && pc == entry_) entered_ = true;
    if (entered_ && pc >= image_lo_ && pc < image_lo_ + 0x80 && pc != image_lo_ + 0x10 /* AIF exit instruction */)
        { crash("jump into the AIF header (likely a call through a NULL or uninitialised function pointer)", pc); return false; }
    if (pc >= kStackTop - kStackSize && pc < kDramSize && !(pc >= hle_code_lo_ && pc < hle_code_hi_))
        { crash("jump into the stack / OS data area", pc); return false; }
    if (pc >= kRamEnd)
        { crash("jump outside RAM", pc); return false; }
    return true;
}

void Runtime::crash(const char* reason, uint32_t pc) {
    if (crashed) return;
    crashed = true;
    cpu.halted = true;
    log("==================== CRASH ====================");
    log("reason: %s", reason);
    { char b[200]; std::snprintf(b, sizeof b, "%s at %08X", reason, pc); crash_reason = b; }
    log("pc=%08X  cpsr=%08X  cycles=%llu", pc, cpu.cpsr(), (unsigned long long)cpu.cycles);
    for (int i = 0; i < 16; i += 4)
        log("r%-2d=%08X  r%-2d=%08X  r%-2d=%08X  r%-2d=%08X", i, cpu.r[i], i + 1, cpu.r[i + 1],
            i + 2, cpu.r[i + 2], i + 3, cpu.r[i + 3]);
    // Last blocks executed, oldest first. The second-to-last one made the bad jump.
    std::string trail;
    uint32_t prev_good = 0;
    for (uint32_t k = 0; k < 64; ++k) {
        uint32_t a = ring_[(ring_pos_ + k) & 63];
        if (!a && trail.empty()) continue;
        char b[12]; std::snprintf(b, sizeof b, "%08X ", a);
        trail += b;
        if (k < 63 && a >= image_lo_ && a < image_hi_) prev_good = a;
    }
    log("last blocks (oldest first): %s", trail.c_str());
    if (prev_good) {
        log("code at the last block inside the game image (%08X):", prev_good);
        for (uint32_t a = prev_good; a < prev_good + 64 && a < kRamEnd - 3; a += 16)
            log("  %08X: %08X %08X %08X %08X", a, mem_r32(&cpu, a), mem_r32(&cpu, a + 4),
                mem_r32(&cpu, a + 8), mem_r32(&cpu, a + 12));
    }
    log("stack (sp=%08X):", cpu.r[13]);
    for (uint32_t a = cpu.r[13] & ~3u, n = 0; n < 4 && a < kRamEnd - 15; ++n, a += 16)
        log("  %08X: %08X %08X %08X %08X", a, mem_r32(&cpu, a), mem_r32(&cpu, a + 4),
            mem_r32(&cpu, a + 8), mem_r32(&cpu, a + 12));
    log("===============================================");
    char msg[256];
    std::snprintf(msg, sizeof msg, "The game stopped: %s at %08X.\n\nDetails are in tdort.log.", reason, pc);
    crash_message = msg;
}


namespace {
// TDORT_RECORD_INPUT=file: write the 3DO buttons held on each frame as a button
// script in the TDORT_PRESS format ("from-to:BUTTONS", one run a line), for the
// comparison tools to replay: play a game in its window once, then replay the
// same presses headless at another scale or on the console. Frame numbers count
// from 1 as in TDORT_PRESS. Loading a save state ends the recording (what came
// before it no longer leads to what follows).
struct InputRecorder {
    FILE* f = nullptr;
    uint32_t bits = 0, from = 0, last = 0;
    bool done = false;
    static constexpr uint32_t kGameButtons = PadUp | PadDown | PadLeft | PadRight | PadA | PadB | PadC |
                                             PadL | PadR | PadX | PadP;
    void close_run() {
        if (!f || !bits) return;
        static const char names[] = "UDLRABClrXP";
        std::string b;
        for (int i = 0; i < 11; ++i) if (bits & (1u << i)) b += names[i];
        if (from == last) std::fprintf(f, "%u:%s\n", from, b.c_str());
        else std::fprintf(f, "%u-%u:%s\n", from, last, b.c_str());
        std::fflush(f);
    }
    void frame(uint32_t n, uint32_t pad) {
        if (done) return;
        if (!f) {
            const char* path = std::getenv("TDORT_RECORD_INPUT");
            if (!path || !*path || !(f = std::fopen(path, "w"))) { done = true; return; }
            std::fprintf(f, "# 3DO to PC button recording: from-to:buttons, frames counted from 1\n"
                            "# (U D L R A B C P=Play X=Stop l r). Replay with TDORT_PRESS=@thisfile or compare.py --press @thisfile\n");
        }
        pad &= kGameButtons;
        if (pad != bits) { close_run(); bits = pad; from = n; }
        last = n;
    }
    void stop(const char* why) {
        if (done || !f) { done = true; return; }
        close_run();
        std::fprintf(f, "# end: %s at frame %u\n", why, last);
        std::fclose(f);
        f = nullptr;
        done = true;
    }
    ~InputRecorder() { stop("game closed"); }
};
InputRecorder g_input_recorder;
}  // namespace

void Runtime::record_input(uint32_t frame, uint32_t pad) { g_input_recorder.frame(frame, pad); }
void Runtime::stop_input_recording(const char* why) { g_input_recorder.stop(why); }

// Rewind snapshots are mostly zero bytes (69% in Escape from Monster Manor):
// runs of 16 or more zeros are left out. Stored as pairs of (literal bytes,
// zero bytes): u32 count, the literal bytes, u32 count of zeros. A 3.5 MB
// state keeps as about 1.2 MB, in a few milliseconds.
static void pack_zeros(const std::vector<uint8_t>& in, std::vector<uint8_t>& out) {
    out.clear();
    out.reserve(in.size() / 2);
    auto put32 = [&](uint32_t v) { const uint8_t* b = reinterpret_cast<const uint8_t*>(&v); out.insert(out.end(), b, b + 4); };
    const size_t n = in.size();
    size_t i = 0;
    while (i < n) {
        // literal bytes up to the next run of 16 zeros
        size_t lit_end = i;
        size_t zero_start = n, zero_end = n;
        while (lit_end < n) {
            const void* z = std::memchr(&in[lit_end], 0, n - lit_end);
            if (!z) { lit_end = n; break; }
            size_t z0 = size_t(static_cast<const uint8_t*>(z) - in.data()), z1 = z0;
            while (z1 < n && in[z1] == 0) ++z1;
            if (z1 - z0 >= 16) { zero_start = z0; zero_end = z1; lit_end = z0; break; }
            lit_end = z1;
        }
        if (lit_end > n) lit_end = n;
        put32(uint32_t(lit_end - i));
        out.insert(out.end(), in.begin() + ptrdiff_t(i), in.begin() + ptrdiff_t(lit_end));
        const size_t zeros = zero_start < n ? zero_end - zero_start : 0;
        put32(uint32_t(zeros));
        i = zero_start < n ? zero_end : lit_end;
    }
}

static void unpack_zeros(const std::vector<uint8_t>& in, std::vector<uint8_t>& out) {
    out.clear();
    size_t i = 0;
    auto get32 = [&]() { uint32_t v = 0; if (i + 4 <= in.size()) std::memcpy(&v, &in[i], 4); i += 4; return v; };
    while (i < in.size()) {
        const uint32_t lit = get32();
        if (i + lit > in.size()) break;
        out.insert(out.end(), in.begin() + ptrdiff_t(i), in.begin() + ptrdiff_t(i + lit));
        i += lit;
        out.resize(out.size() + get32(), 0);
    }
}

int Runtime::run(Platform* platform) {
    // Instructions per frame: the ARM60 runs 12.5 MHz from DRAM with no cache,
    // so an instruction takes about cfg.cpi cycles on average.
    static const double cpi = [this] { const char* e = std::getenv("TDORT_CPI"); return e ? std::max(0.25, std::atof(e)) : cfg.cpi; }();
    const uint64_t per_frame = uint64_t(double(cfg.cpu_hz) / cfg.refresh_hz / cpi);
    {   // TDORT_TIMING=old: every instruction takes one cycle (the model before ARM60 timing)
        const char* t = std::getenv("TDORT_TIMING");
        cpu.real_timing = !(t && std::string(t) == "old");
        if (!cpu.real_timing) log("timing: 1 cycle per instruction (TDORT_TIMING=old)");
        cpu.mul_timing = std::getenv("TDORT_OLD_MUL_TIMING") == nullptr;
        if (const char* n = std::getenv("TDORT_N_CLOCKS")) {
            cpu.n_clocks = uint32_t(std::min(8l, std::max(1l, std::strtol(n, nullptr, 10))));
            log("timing: a non-sequential memory cycle takes %u clocks (TDORT_N_CLOCKS)", cpu.n_clocks);
        }
    }
    uint32_t busy_frames = 0;
    static const bool speed_trace = std::getenv("TDORT_SPEED_TRACE") != nullptr;
    std::vector<int16_t> mixbuf;
    const int audio_frames = Audio::kRate / int(cfg.refresh_hz);
    mixbuf.resize(size_t(audio_frames) * 2);
    const std::filesystem::path state_dir = std::filesystem::u8path(cfg.data_dir).parent_path() / "savestates";
    platform->state_folder(state_dir.u8string());
    platform->hd_pack(hd_ && hd_->has_pack());
    platform->fps60_available(has_fps60_patch());
    // Save states, between frames: a key in the window (F5 save, F6 load, or the
    // pause menu), TDORT_STATE_SAVE / TDORT_STATE_LOAD=<frame>:<slot> (tests,
    // headless), or --resume at the start (slot 0: resume.state, which the
    // window saves on quitting). False if the game can't go on.
    bool resume_pending = cfg.resume;
    auto handle_states = [&]() -> bool {
        int slot = 1;
        int req = platform->take_state_request(slot);
        static const char* env_save = std::getenv("TDORT_STATE_SAVE");
        static const char* env_load = std::getenv("TDORT_STATE_LOAD");
        unsigned ef = 0; int es = 1;
        if (!req && env_save && std::sscanf(env_save, "%u:%d", &ef, &es) >= 1 && ef == frames_) { req = 1; slot = es; }
        if (!req && env_load && std::sscanf(env_load, "%u:%d", &ef, &es) >= 1 && ef == frames_) { req = 2; slot = es; }
        if (!req && resume_pending) { req = 2; slot = 0; }
        resume_pending = false;
        if (!req || !os) return true;
        const std::string file = (state_dir / (slot == 0 ? std::string("resume.state") : "slot" + std::to_string(slot) + ".state")).u8string();
        std::string err;
        if (req == 1) {
            const bool ok = save_state(file, err);
            if (ok && slot > 0) platform->state_saved(slot);
            platform->notify(ok ? "Saved to slot " + std::to_string(slot) : "Save failed: " + err);
            return true;
        }
        stop_input_recording("save state loaded");
        const bool ok = load_state(file, err);
        // (no place saved yet is no news: --resume in a Steam shortcut, the first time)
        if (slot == 0) { if (ok || err != "empty slot") platform->notify(ok ? "Continuing where you left off" : "Couldn't continue (" + err + "): starting the game over"); }
        else platform->notify(ok ? "Loaded slot " + std::to_string(slot) : "Slot " + std::to_string(slot) + ": " + err);
        if (!ok) log("load state %s: %s", file.c_str(), err.c_str());
        return !crashed;
    };
    // The picture of the frame just run, to the window.
    auto show_frame = [&]() -> const uint32_t* {
        // Internal resolution (1..4): TDORT_SCALE if set, else the player's
        // choice (F12 on Windows), else as on the console.
        static const int env_scale = [] { const char* e = std::getenv("TDORT_SCALE"); return e ? std::atoi(e) : 0; }();
        const int want_scale = platform->render_scale();
        gfx->set_scale(env_scale > 0 ? env_scale : want_scale > 0 ? want_scale : 1);
        const uint32_t* pixels = gfx->scan_out();
        // For a game with a 60 fps section: count the pictures that changed,
        // so tdort.log can say how many new pictures a second the game drew
        // with the switch off and on (trying the switch on a new game needs
        // only a section with fps60=1). TDORT_OLD_NO_PICTURE_COUNT=1: not counted.
        static const bool count_pictures = !std::getenv("TDORT_OLD_NO_PICTURE_COUNT") && has_fps60_patch();
        if (count_pictures && pixels) {
            uint64_t h = 1469598103934665603ull;
            for (int i = 0; i < Gfx::kWidth * Gfx::kHeight; i += 2) h = (h ^ (uint64_t(pixels[i]) << 32 ^ pixels[i + 1])) * 1099511628211ull;
            static uint64_t last = 0;
            if (h != last) { ++new_pictures; last = h; }
        }
        platform->note_display_width(gfx->display_width());
        platform->present(gfx->out_frame(), gfx->out_width(), gfx->out_height());
        return pixels;
    };
    // Rewind: a snapshot of the machine every kRewindEvery frames, the last
    // TDORT_REWIND_SECONDS (default 20; 0 = none) of them kept in memory,
    // packed (about 1 MB each, so 20 seconds take about 100 MB). Holding the
    // rewind button goes back one snapshot every third frame shown, so time
    // runs backwards at about five times normal speed.
    constexpr uint32_t kRewindEvery = 15;
    static const double rewind_secs = [] { const char* e = std::getenv("TDORT_REWIND_SECONDS"); return e ? std::max(0.0, std::atof(e)) : 20.0; }();
    std::vector<uint8_t> rewind_raw;                  // a snapshot unpacked
    const size_t rewind_max = platform->keeps_rewind() ? size_t(rewind_secs * cfg.refresh_hz / kRewindEvery) : 0;
    std::deque<std::vector<uint8_t>> rewind_buf;
    std::vector<std::vector<uint8_t>> rewind_spare;   // buffers to reuse
    uint32_t rewind_tick = 0;
    bool rewind_told_end = false;
    int ff_count = 0;
    while (!cpu.halted) {
        if (!platform->pump()) break;
        pad_state = platform->pad();
        if (platform->paused()) {   // pause menu: the game's time stands still
            if (!handle_states()) break;
            platform->wait_frame(cfg.refresh_hz);
            continue;
        }
        if (rewind_max && platform->rewinding()) {
            if (rewind_tick++ % 3 == 0) {
                if (!rewind_buf.empty()) {
                    std::vector<uint8_t> snap = std::move(rewind_buf.back());
                    rewind_buf.pop_back();
                    stop_input_recording("rewound");
                    unpack_zeros(snap, rewind_raw);
                    if (!restore(rewind_raw)) break;
                    rewind_spare.push_back(std::move(snap));
                    if (cfg.trace || std::getenv("TDORT_TEST_REWIND")) log("rewind: back to frame %u", frames_);
                    show_frame();
                    rewind_told_end = false;
                } else if (!rewind_told_end) {
                    platform->notify("Can't rewind any further");
                    rewind_told_end = true;
                }
            }
            platform->wait_frame(cfg.refresh_hz);
            continue;
        }
        rewind_tick = 0;
        {   // TDORT_AUTO_RESUME=1 (batch tests only): Play/Pause is Start on title
            // screens but Pause in play, so a scripted press could leave a game on
            // its pause screen for the rest of the test (Club 3DO, Creature Shock,
            // Samurai Shodown, Who Shot Johnny Rock in the Dec 7 batch). When the
            // picture was changing before a press, then froze within a second
            // after it and stayed frozen for two more seconds, press Play/Pause
            // once more, and say so in the log.
            static const bool auto_resume = std::getenv("TDORT_AUTO_RESUME") != nullptr;
            static bool held = false, armed = false, moving_before = false;
            static uint32_t released = 0, inject_until = 0;
            if (auto_resume) {
                const uint32_t now = frames_ + 1;
                if (now <= inject_until) pad_state |= PadP;
                else if (pad_state & PadP) held = true;
                else if (held) {
                    held = false; armed = true; released = now;
                    moving_before = now < screen_change_frame_ + 120;
                }
                if (armed && now >= released + 180) {
                    armed = false;
                    if (moving_before && screen_change_frame_ <= released + 60) {
                        log("test input: the picture froze after Play/Pause at frame %u (a pause screen?); pressing Play/Pause again", released);
                        inject_until = now + 6;
                        pad_state |= PadP;
                    }
                }
            }
        }
        record_input(frames_ + 1, pad_state);
        {   // F2: next disc (for games that notice a disc change some other way)
            static uint32_t prev = 0;
            if ((pad_state & PadNextDisc) && !(prev & PadNextDisc) && os) os->next_disc();
            prev = pad_state;
        }
        if (!handle_states()) break;
        if (rewind_max && frames_ % kRewindEvery == 0) {
            std::vector<uint8_t> snap;
            if (rewind_buf.size() >= rewind_max) { snap = std::move(rewind_buf.front()); rewind_buf.pop_front(); }
            else if (!rewind_spare.empty()) { snap = std::move(rewind_spare.back()); rewind_spare.pop_back(); }
            snapshot(rewind_raw);
            pack_zeros(rewind_raw, snap);
            if (static const bool check = std::getenv("TDORT_TEST_REWIND") != nullptr; check) {   // tests: the packing loses nothing
                std::vector<uint8_t> back;
                unpack_zeros(snap, back);
                if (back != rewind_raw) log("rewind: snapshot packing lost data at frame %u", frames_);
            }
            rewind_buf.push_back(std::move(snap));
        }
        mem.host_call = "a device completing at the frame start";
        // The 60 fps switch (pause menu; TDORT_FPS60=1/0 for tests): only for a
        // game whose patches.cfg has a 60 fps patch. On, the patch is applied and
        // the console runs boost times faster (TDORT_FPS60_BOOST, else the
        // patch's boost=, default 4: Crash 'n Burn's races then draw every
        // frame; Killing Time asks for 6).
        {
            static const bool have = has_fps60_patch();
            static const char* env = std::getenv("TDORT_FPS60");
            static const double kBoost = [this] { const char* e = std::getenv("TDORT_FPS60_BOOST"); return e ? std::clamp(std::atof(e), 1.0, 16.0) : fps60_boost(); }();
            const bool want = env ? std::atoi(env) != 0 : platform->fps60_wanted();
            if (have && want != fps60_on) log("60 fps %s at frame %u", want ? "on" : "off", frames_);
            fps60_on = have && want;
            // The PC's share: with 60 fps on, a game draws up to three times as
            // many pictures, each drawn at the chosen resolution, and in a busy
            // moment the PC can run out of time for a frame (Crash 'n Burn at
            // 4x slowed down in races with several cars). Then the console runs
            // less fast, down to its own speed, until the PC has room again: the
            // game keeps its pace and draws fewer pictures meanwhile. Only where
            // frames keep real time (a window); TDORT_FPS60_ADAPT=1 headless,
            // =0 never (a fixed boost, as before).
            static const int adapt_env = [] { const char* e = std::getenv("TDORT_FPS60_ADAPT"); return e ? std::atoi(e) : -1; }();
            const bool adapt = adapt_env < 0 ? platform->paced() : adapt_env != 0;
            static double ema = 0, cur = 0;
            if (!fps60_on) { boost = 1.0; cur = kBoost; ema = 0; }
            else if (!adapt) boost = kBoost;
            else {
                const double budget = 1000.0 / double(cfg.refresh_hz);
                // A single long frame (a save state loading, a disc read) is
                // smoothed out: only a run of long frames backs off.
                ema = ema == 0 ? std::min(work_ms, budget) : ema * 0.85 + std::min(work_ms, budget * 3) * 0.15;
                if (ema > budget * 0.85) cur = std::max(1.0, cur - 0.25);        // falling behind: back off quickly
                else if (ema < budget * 0.6) cur = std::min(kBoost, cur + 0.05);   // room: speed up slowly
                boost = cur;
                // every 10 seconds, what it did (tdort.log)
                static double sum_b = 0, sum_w = 0, max_w = 0; static int n = 0, logged = 0;
                sum_b += boost; sum_w += work_ms; max_w = std::max(max_w, work_ms);
                if (++n >= 600) {
                    if (logged++ < 60)
                        log("60 fps, frames %u-%u: console speed x%.2f on average (x%.1f at most), PC time %.1f ms a frame (max %.1f) of %.1f",
                            frames_ - 599, frames_, sum_b / n, kBoost, sum_w / n, max_w, budget);
                    sum_b = sum_w = max_w = 0; n = 0;
                }
            }
        }
        // Every 10 seconds (600 frames at 60 Hz), for a game with a 60 fps
        // section: how many new pictures a second it drew, switch on or off.
        if (static const bool have = has_fps60_patch() && !std::getenv("TDORT_OLD_NO_PICTURE_COUNT"); have) {
            static uint32_t n = 0, from = frames_, logged = 0; static double sum_b = 0; static bool was_on = fps60_on, mixed = false;
            sum_b += boost; mixed = mixed || fps60_on != was_on; was_on = fps60_on;
            const uint32_t span = std::max(1u, cfg.refresh_hz) * 10;
            if (++n >= span) {
                if (logged++ < 200)
                    log("pictures, frames %u-%u: %.1f new a second, 60 fps %s, console speed x%.2f", from, frames_, new_pictures * double(cfg.refresh_hz) / n,
                        mixed ? "switched during these" : fps60_on ? "on" : "off", sum_b / n);
                n = 0; from = frames_ + 1; new_pictures = 0; sum_b = 0; mixed = false;
            }
        }
        if (!patches_.empty()) apply_patches();
        if (os) {
            const uint32_t pad2 = platform->pad2();     // reads the controller, then says whether it is there
            os->frame(pad_state, pad2, platform->has_pad2());
        }
        // Debugging aid: TDORT_TRACE_FROM=<frame> turns on --trace at that frame
        // (a full trace of a long session is too big to keep).
        if (static const char* tf = std::getenv("TDORT_TRACE_FROM"); tf && frames_ + 1 == uint32_t(std::strtoul(tf, nullptr, 10))) cfg.trace = true;
        if (mem.watch_hi)   // a save-state load restores the code marks: put the watch back
            for (uint32_t g = mem.watch_lo >> kGranuleShift; g <= (mem.watch_hi - 1) >> kGranuleShift; ++g)
                if (!mem.code_granule[g]) mem.code_granule[g] = 2;
        if (os && ++frames_ % 120 == 0 && (frames_ <= 120 * 30 || std::getenv("TDORT_AUDIO_STATUS")))
            log("%s", os->status_line(frames_).c_str());
        const uint64_t frame_start = cpu.cycles;
        const uint64_t per_frame_now = uint64_t(double(per_frame) * boost);   // more work a frame with the 60 fps switch
        frame_start_cycles = frame_start; frame_cycles = per_frame_now;
        // Frames end on a fixed timeline. Work that runs past a frame's end (the
        // cel engine's drawing, which stalls the CPU until it finishes) comes off
        // the next frames instead of being forgotten: Escape from Monster Manor's
        // 3D costs about four frames of drawing, and with a fresh budget every
        // frame it ran at 30 frames a second where the console runs at 14.
        // TDORT_OLD_FRAME_BUDGET=1: every frame gets a full budget.
        static const bool old_budget = std::getenv("TDORT_OLD_FRAME_BUDGET") != nullptr;
        static uint64_t frame_end = 0;
        // (A jump of the clock, such as a save state loaded, starts the timeline again.)
        if (old_budget || frame_end == 0 || frame_start > frame_end + 300 * per_frame || frame_start + 300 * per_frame < frame_end)
            frame_end = frame_start;
        frame_end += per_frame_now;
        if (cpu.cycles < frame_end) run_for(frame_end - cpu.cycles);
        // Time passes while the game waits for the vertical blank, just as the
        // real clock keeps running while the CPU idles. Without this the clock
        // (timer device, SampleSystemTime) only counted executed instructions,
        // so a game that mostly waits saw seconds take minutes: Jurassic Park
        // Interactive held its "3 seconds" copyright screen forever.
        static uint64_t used_sum = 0;
        used_sum += std::min<uint64_t>(cpu.cycles - frame_start, per_frame_now);
        if (cpu.cycles < frame_end) cpu.cycles = frame_end;
        else ++busy_frames;          // the game used the whole frame: it runs as fast as the CPU allows
        if (boost != 1.0) {          // the extra cycles were work, not time: the game's clock leaves them out
            const uint64_t spent = cpu.cycles - frame_start;
            clock_extra += spent - uint64_t(double(spent) / boost);
        }
        if (speed_trace && frames_ % 120 == 0) {
            log("speed: %u of the last 120 frames used all the CPU; average load %.0f%%", busy_frames, 100.0 * double(used_sum) / double(per_frame * 120));
            busy_frames = 0; used_sum = 0;
        }
        // Debugging aid: TDORT_DUMPMEM=frame:addr:len writes guest memory to mem_<frame>.bin.
        if (const char* dm = std::getenv("TDORT_DUMPMEM")) {
            unsigned f = 0, a = 0, l = 0;
            if (std::sscanf(dm, "%u:%x:%x", &f, &a, &l) == 3 && f == frames_ && a + uint64_t(l) <= mem.ram.size()) {
                char name[64]; std::snprintf(name, sizeof name, "mem_%u.bin", f);
                if (FILE* fp = std::fopen(name, "wb")) { std::fwrite(&mem.ram[a], 1, l, fp); std::fclose(fp); }
            }
        }
        // TDORT_HD=0/1 overrides the pause menu's HD textures (comparison
        // videos: off unless the Compare tab's HD textures box is ticked).
        static const char* env_hd = std::getenv("TDORT_HD");
        if (hd_) hd_->enabled = (env_hd && *env_hd) ? std::atoi(env_hd) != 0 : platform->hd_wanted();
        // TDORT_SMOOTH=0 turns the pause menu's Smoothing off whatever the
        // window says (comparison videos, which record without a window).
        static const char* env_smooth = std::getenv("TDORT_SMOOTH");
        gfx->smooth_on = (env_smooth && *env_smooth) ? std::atoi(env_smooth) != 0 : platform->smooth_wanted();
        if (mem.null_store && ++mem.null_store > 120) mem.null_store = 0;
        const uint32_t* pixels = show_frame();
        // textures/missing.txt about once a minute too, not only at the end: a game ended
        // from Task Manager (or a crash) still leaves the list of the last minute.
        if (hd_ && hd_->has_pack() && frames_ % 3600 == 0) hd_->write_missing();
        if (frames_ % 10 == 0) {     // when the picture last changed, for the diagnosis report
            uint64_t h = 1469598103934665603ull;
            uint32_t lit = 0;
            for (int i = 0; i < Gfx::kWidth * Gfx::kHeight; i += 7) { h = (h ^ pixels[i]) * 1099511628211ull; lit |= pixels[i] & 0x00F8F8F8u; }
            screen_black_ = lit == 0;
            if (h != screen_hash_) { screen_hash_ = h; screen_change_frame_ = frames_; }
        }
        audio->mix(mixbuf.data(), audio_frames);
        // Fast-forward: speed() game frames for each frame of real time; the
        // sound is left out meanwhile (it would only pile up).
        const int spd = platform->speed();
        // the PC's time for this frame's work, from the end of the last frame's
        // wait (the 60 fps switch watches it)
        static auto woke = std::chrono::steady_clock::now();
        work_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - woke).count();
        if (spd <= 1) {
            ff_count = 0;
            platform->queue_audio(mixbuf.data(), audio_frames);
            platform->wait_frame(cfg.refresh_hz);
        } else if (++ff_count >= spd) {
            ff_count = 0;
            platform->wait_frame(cfg.refresh_hz);
        }
        woke = std::chrono::steady_clock::now();
    }
    // Closing the window keeps the player's place: the launcher's Continue
    // starts from it (--resume). Not after a crash or the game ending itself,
    // nor in the first five seconds (a game closed straight after starting
    // shouldn't replace a place further in).
    if (os && !crashed && !cpu.halted && frames_ >= 300 && platform->wants_resume_save()) {
        std::string err;
        if (!save_state((state_dir / "resume.state").u8string(), err)) log("resume state: %s", err.c_str());
    }
    if (gfx && gfx->smooth_frames)
        log("Pictures the game drew itself, enlarged smoothly: %llu times, %llu pixels on average",
            (unsigned long long)gfx->smooth_frames, (unsigned long long)(gfx->smooth_pixels / gfx->smooth_frames));
    if (gfx && gfx->video_cels)
        log("Video cels (not collected or listed as missing): %llu (at %llu addresses)", (unsigned long long)gfx->video_cels, (unsigned long long)gfx->video_addrs);
    if (hd_) hd_->flush();               // pictures still being saved
    if (hd_ && hd_->video_dumped)
        log("Video frames saved to textures\\video\\dump\\: %llu", (unsigned long long)hd_->video_dumped);
    if (hd_ && hd_->screen_dumped)
        log("Video screens saved to textures\\video\\screen\\dump\\: %llu", (unsigned long long)hd_->screen_dumped);
    if (hd_ && hd_->screen_hd + hd_->screen_plain)
        log("Video screens shown from textures\\video\\screen\\: %llu of %llu", (unsigned long long)hd_->screen_hd,
            (unsigned long long)(hd_->screen_hd + hd_->screen_plain));
    if (hd_ && hd_->video_hd + hd_->video_plain)
        log("Video frames drawn from textures\\video\\: %llu of %llu", (unsigned long long)hd_->video_hd,
            (unsigned long long)(hd_->video_hd + hd_->video_plain));
    if (hd_ && hd_->has_pack()) hd_->write_missing();
    if (hd_ && hd_->has_pack() && hd_->drawn_hd + hd_->drawn_plain)
        log("HD textures: %llu of %llu cels drawn at 2x-4x had a replacement (%.0f%%)", (unsigned long long)hd_->drawn_hd,
            (unsigned long long)(hd_->drawn_hd + hd_->drawn_plain), 100.0 * double(hd_->drawn_hd) / double(hd_->drawn_hd + hd_->drawn_plain));
    else if (hd_ && hd_->has_pack())
        log("HD textures: nothing was drawn at 2x-4x detail, so the pack wasn't used (F12 or the pause menu's Detail)");
    if (hd_ && hd_->dumping()) log("HD textures: %zu new pictures saved to textures\\dump\\", hd_->dumped());
    if (os) {
        const std::string verdict = os->write_report(crashed ? "crashed" : cpu.halted ? "exited" : "stopped", screen_change_frame_);
        log("diagnosis: %s", verdict.c_str());
    }
    if (crashed) { platform->fatal(crash_message.c_str()); return 3; }
    log("guest %s, r0=%u", cpu.halted ? "exited" : "stopped", cpu.r[0]);
    return int(cpu.r[0]);
}

// A write to address 0 makes the console crash and start the disc again, and
// one disc does it on purpose: the European 3DO Interactive Sampler's launcher
// leaves the note /NVRAM/LaunchOrionOffroad and writes there, and its next
// start finds the note and plays that demo. Here the main program is at
// address 0, so the write does nothing; the program then ended, and the game
// closed. A program that ends within two seconds of such a write starts
// again. TDORT_OLD_REBOOT=1: it closes.
bool Runtime::wants_reboot() const {
    static const bool old = std::getenv("TDORT_OLD_REBOOT") != nullptr;
    return !old && mem.null_store && cpu.halted && !crashed && frames_ >= 120;
}

// ---- HLE plumbing ---------------------------------------------------------

void Runtime::register_swi(uint32_t number, std::string name, HleFn fn, bool stub) {
    swis_[number] = HleEntry{std::move(name), std::move(fn), 0, stub};
}

// What a folio call that doesn't enter the kernel costs, from the jump to the
// return, timed as in os_call_clocks over eight games. Bust-A-Move's demo maps
// 20 cels a picture (MapCel), and at 200 clocks each ran 10% fast; at the same
// flat cost, Wolfenstein's million and a half item lookups and CyberDillo's
// reads of the audio clock cost twice to six times too much.
static uint32_t library_call_clocks(const std::string& name) {
    static const std::map<std::string, uint32_t> t = {
        {"kernel[-2]", 32}, {"kernel[-4]", 32}, {"kernel[-6]", 32}, {"kernel[-7]", 2300}, {"kernel[-8]", 1200},
        {"kernel[-12]", 96}, {"kernel[-13]", 64}, {"kernel[-14]", 64}, {"kernel[-15]", 128}, {"kernel[-16]", 128},
        {"Graphics[-1]", 896}, {"Graphics[-15]", 448}, {"Graphics[-20]", 480}, {"Graphics[-22]", 2048},
        {"Graphics[-28]", 416}, {"Graphics[-29]", 416}, {"Graphics[-40]", 1312},
        {"audio[-36]", 5000}, {"audio[-37]", 6000}, {"audio[-42]", 32},
        {"Operamath[-2]", 48}, {"Operamath[-3]", 80}, {"Operamath[-5]", 96}, {"Operamath[-8]", 96},
    };
    const auto it = t.find(name);
    return it == t.end() ? 0 : it->second;
}

uint32_t Runtime::register_trap(std::string name, HleFn fn, bool stub) {
    const uint32_t clocks = library_call_clocks(name);
    traps_.push_back(HleEntry{std::move(name), std::move(fn), 0, stub, clocks});
    return kTrapBase + uint32_t(traps_.size() - 1) * 4;
}

// TDORT_DUMP_API=file: the OS calls this runtime provides, for checking
// against the 3DO's own tables (tools/api_coverage.py).
void Runtime::dump_api(const char* path) const {
    FILE* f = std::fopen(path, "w");
    if (!f) return;
    for (const auto& t : traps_) std::fprintf(f, "vector\t%s\t%s\n", t.name.c_str(), t.stub ? "stub" : "impl");
    for (const auto& [n, e] : swis_) std::fprintf(f, "swi\t%06X\t%s\t%s\n", n, e.name.c_str(), e.stub ? "stub" : "impl");
    std::fclose(f);
}

// True if this exact call (site and first two arguments) was logged recently:
// retried waits would otherwise flood the history.
bool Runtime::repeat_call(uint32_t site, uint32_t a0, uint32_t a1) {
    static const bool all = std::getenv("TDORT_TRACE_ALL") != nullptr;   // log every call, repeats included
    if (all) return false;
    const uint64_t key = (uint64_t(site) << 32) ^ (uint64_t(a0) * 2654435761u) ^ a1;
    for (uint64_t k : recent_calls_) if (k == key) return true;
    recent_calls_[recent_pos_++ % 16] = key;
    return false;
}

// TDORT_WATCH=<hex address>: logs when that word changes, checked at each OS
// call (so the change happened since the previous call).
static void watch_check(Runtime& rt, const char* what) {
    static const uint32_t addr = [] { const char* w = std::getenv("TDORT_WATCH"); return w ? uint32_t(std::strtoul(w, nullptr, 16)) : 0u; }();
    static uint32_t last = 0; static bool init = false;
    if (!addr || addr + 4 > kRamEnd) return;
    const uint32_t v = load_be32(&rt.mem.ram[addr]);
    if (!init) {
        init = true; last = v; rt.log("watch %08X: %08X at the first OS call", addr, v);
        return;
    }
    if (v != last) {
        // When the word is in recompiled code, the memory tracker also knows
        // who wrote there first (a guest pc, or an OS call).
        const uint32_t g = addr >> kGranuleShift;
        char by[96] = "";
        if (rt.mem.granule_dirty[g])
            std::snprintf(by, sizeof by, "; code first overwritten by %s%08X", rt.mem.dirty_by[g] == 0xFFFFFFFFu ? "the OS " : "pc ",
                          rt.mem.dirty_by[g]);
        rt.log("watch %08X: %08X -> %08X before %s (pc=%08X lr=%08X)%s", addr, last, v, what, rt.cpu.r[15], rt.cpu.r[14], by);
        if (rt.mem.granule_dirty[g] && rt.mem.dirty_by[g] == 0xFFFFFFFFu && rt.mem.dirty_call[g]) rt.log("      (during %s)", rt.mem.dirty_call[g]);
        last = v;
    }
}

// Time the OS itself would spend on a call: Portfolio enters the kernel
// through a SWI, checks the arguments and finds the item. Here the call costs
// nothing on the guest CPU, so it is charged what the console spends: these
// are clocks from the SWI to the return, timed on the reference emulator
// (whose OS is the console's own) over six games, which agree closely. Calls
// that wait for something, or not in the table, cost a flat 200. Theme Park's
// intro film makes and deletes an IOReq for each clock read and delay: at 200
// clocks each a picture took 71 ms, where the console takes about 79.
// TDORT_OLD_OS_COST=1: every call costs the same. TDORT_OS_CYCLES=<clocks>
// sets that flat cost for all of them (0 = free).
static uint32_t os_call_clocks(uint32_t swi, uint32_t library = 0) {
    static const char* const flat_env = std::getenv("TDORT_OS_CYCLES");
    static const uint32_t flat = flat_env ? uint32_t(std::strtoul(flat_env, nullptr, 10)) : 200u;
    static const bool one_cost = flat_env || std::getenv("TDORT_OLD_OS_COST") != nullptr;
    if (one_cost) return flat;
    if (library) return library;
    switch (swi) {
    case 0x10000: return 3400;   // CreateSizedItem (an IOReq: 2600 and up)
    case 0x10002: return 450;    // SendSignal
    case 0x10003: return 2300;   // DeleteItem
    case 0x10004: return 2800;
    case 0x10005: return 540;    // OpenItem
    case 0x10006: case 0x10007: return 380;
    case 0x10008: return 760;
    case 0x1000D: return 1800;
    case 0x1000E: return 510;
    case 0x10010: return 1040;
    case 0x10012: return 1180;
    case 0x10013: return 380;
    case 0x10014: return 1950;
    case 0x10018: return 1040;   // SendIO
    case 0x10021: return 1940;
    case 0x10025: return 1410;
    case 0x10028: return 860;
    case 0x20003: return 450;
    case 0x20009: return 420;
    case 0x20013: case 0x20014: return 380;
    case 0x2002D: return 700;    // DrawCels (its drawing time is charged by the cel engine's rate)
    case 0x30001: return 4200;
    case 0x3000B: return 4300;
    case 0x40000: return 530;
    case 0x40001: return 3000;
    case 0x40002: return 1250;
    case 0x40008: return 5600;
    case 0x4000C: return 6900;
    case 0x4000D: return 910;
    case 0x40011: case 0x40016: return 500;
    case 0x40015: case 0x4001A: case 0x4001E: return 380;
    case 0x40019: return 670;
    case 0x4001B: return 1150;
    case 0x40020: return 610;
    default: return flat;
    }
}

bool Runtime::handle_swi(uint32_t comment, uint32_t pc) {
    ++stats.hle_calls;
    if (cpu.real_timing) cpu.cycles += os_call_clocks(comment);
    { char w[32]; std::snprintf(w, sizeof w, "SWI %X", comment); watch_check(*this, w); }
    auto it = swis_.find(comment);
    if (it == swis_.end()) {
        // A folio number of 16 or more names no folio (the kernel would end the
        // task). Such "SWIs" are data the game runs through: Lost Eden calls a
        // function by way of two path strings in front of it ("ED/C/VIRGIN"),
        // whose bytes decode as conditional SWIs; on the console they don't
        // run. Registers are left alone for those, so the function still gets
        // its argument in r0. TDORT_OLD_BADSWI=1: return 0 for them too.
        static const bool old_bad = std::getenv("TDORT_OLD_BADSWI") != nullptr;
        const bool no_folio = (comment >> 16) >= 16 && !old_bad;
        if (unknown_swis_.insert(comment).second)
            log("unimplemented SWI 0x%06X at %08X (r0=%08X r1=%08X lr=%08X sp=%08X) -> %s",
                comment, pc, cpu.r[0], cpu.r[1], cpu.r[14], cpu.r[13], no_folio ? "no such folio, ignored" : "returning 0");
        if (!no_folio) cpu.r[0] = 0;
        return false;
    }
    ++it->second.calls;
    if ((cfg.trace || stats.hle_calls <= kHistoryCalls) && !repeat_call(pc, cpu.r[0], cpu.r[1]))
        log("call %llu: %s(%08X, %08X, %08X, %08X) at %08X", (unsigned long long)stats.hle_calls,
            it->second.name.c_str(), cpu.r[0], cpu.r[1], cpu.r[2], cpu.r[3], pc);
    if (os) os->note_call(it->second.name.c_str(), cpu.r, pc);
    mem.host_call = it->second.name.c_str();
    cpu.r[15] = pc + 4;          // handlers may redirect by writing r15
    retry_pc = pc;
    it->second.fn(&cpu);
    return cpu.halted || cpu.r[15] != pc + 4;
}

void Runtime::handle_trap(uint32_t addr) {
    ++stats.hle_calls;
    uint32_t idx = (addr - kTrapBase) / 4;
    if (cpu.real_timing) cpu.cycles += os_call_clocks(0, idx < traps_.size() ? traps_[idx].clocks : 0);
    watch_check(*this, idx < traps_.size() ? traps_[idx].name.c_str() : "trap");
    const uint32_t ret = cpu.r[14];
    cpu.r[15] = ret;             // default: behave like a function that returns
    retry_pc = addr;             // a blocked vector call re-enters the trap (lr unchanged)
    if (idx < traps_.size()) {
        ++traps_[idx].calls;
        if (os) os->note_call(traps_[idx].name.c_str(), cpu.r, ret - 4);
        mem.host_call = traps_[idx].name.c_str();
        if ((cfg.trace || stats.hle_calls <= kHistoryCalls) && !repeat_call(ret - 4, cpu.r[0], cpu.r[1]))
            log("call %llu: %s(%08X, %08X, %08X, %08X) from %08X", (unsigned long long)stats.hle_calls,
                traps_[idx].name.c_str(), cpu.r[0], cpu.r[1], cpu.r[2], cpu.r[3], ret - 4);
        traps_[idx].fn(&cpu);
    } else {
        log("jump to unregistered trap %08X; halting", addr);
        cpu.halted = true;
    }
}

uint32_t Runtime::hle_alloc(uint32_t size, uint32_t align) {
    uint32_t a = (hle_heap_ + align - 1) & ~(align - 1);
    if (a + size > hle_heap_end_) { log("HLE heap exhausted"); return 0; }
    hle_heap_ = a + size;
    std::memset(&mem.ram[a], 0, size);
    return a;
}

uint32_t Runtime::hle_code(const uint32_t* words, size_t count) {
    const uint32_t a = hle_alloc(uint32_t(count * 4));
    if (!a) return 0;
    for (size_t i = 0; i < count; ++i) {
        mem.ram[a + i * 4] = uint8_t(words[i] >> 24); mem.ram[a + i * 4 + 1] = uint8_t(words[i] >> 16);
        mem.ram[a + i * 4 + 2] = uint8_t(words[i] >> 8); mem.ram[a + i * 4 + 3] = uint8_t(words[i]);
    }
    if (!hle_code_lo_) hle_code_lo_ = a;
    hle_code_lo_ = std::min(hle_code_lo_, a);
    hle_code_hi_ = std::max(hle_code_hi_, a + uint32_t(count * 4));
    return a;
}

} // namespace tdort
