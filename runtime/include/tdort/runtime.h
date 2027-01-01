// tdort/runtime.h - hybrid execution runtime linked into every converted game.
#pragma once
#include <cstdint>
#include <cstdio>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "cpu.h"
#include "memory.h"

namespace tdort {

using BlockFn = void (*)(Cpu*);

// One recompiled basic block, emitted by the converter.
struct RecompEntry {
    uint32_t guest_addr;
    uint32_t byte_len;
    BlockFn  fn;
};

// A block of another program on the disc, translated relative to where that
// program is loaded (see ModuleInfo).
struct ModuleEntry {
    uint32_t offset;             // from the program's load address
    uint32_t byte_len;
    uint32_t check;              // fnv1a-32 of the block's instruction words
    BlockFn  fn;                 // runs with Cpu::mod_base = load address
};
struct ModuleInfo {
    const char* name;            // path on the disc
    const char* file_hash;       // fnv1a64 hex of the file
    uint32_t    entry_offset;    // the entry point (after the AIF header has relocated the image)
    uint32_t    count;
    const ModuleEntry* entries;
};

// Symbols provided by the generated code of each converted game.
extern "C" const RecompEntry tdort_recomp_table[];
extern "C" const uint32_t    tdort_recomp_count;
extern "C" const char        tdort_image_hash[];     // fnv1a64 hex of the LaunchMe image
extern "C" const char        tdort_game_name[];
extern "C" const uint32_t    tdort_image_base;
extern "C" const ModuleInfo  tdort_modules[];
extern "C" const uint32_t    tdort_module_count;

// Host side of an HLE call. Arguments in r0-r3 (+stack), result in r0.
using HleFn = std::function<void(Cpu*)>;

struct HleEntry { std::string name; HleFn fn; uint64_t calls = 0; bool stub = false; uint32_t clocks = 0; };   // clocks: what the call costs (0: the flat cost)

struct Platform;   // platform.h
struct AifImage;   // aif.h
class  Portfolio;  // OS replacement (src/hle_os.h)
class  Gfx;        // gfx.h
class  Audio;      // audio.h

struct RuntimeConfig {
    std::string data_dir   = "data";          // extracted disc contents
    std::string launch_me  = "LaunchMe";      // executable path relative to data_dir
    std::string hints_out  = "interp_hits.txt";
    bool interp_only       = false;           // ignore recompiled code (debugging)
    bool trace             = false;
    uint32_t cpu_hz        = 12500000;        // ARM60 at 12.5 MHz
    double   cpi           = 1.0;             // average cycles per instruction (TDORT_CPI overrides)
    uint32_t refresh_hz    = 60;
    bool rebooted          = false;           // the program restarted the console: go on in the same window and log
    bool resume            = false;           // --resume: start from savestates\resume.state (the launcher's Continue)
};

struct Stats {
    uint64_t recomp_blocks = 0, interp_blocks = 0, hle_calls = 0, invalidations = 0;
};

class HdTextures;

class Runtime {
    friend struct StateIO;   // savestate.cpp
public:
    explicit Runtime(RuntimeConfig cfg);
    ~Runtime();

    bool load_game(std::string& err);       // load LaunchMe, verify hash, set entry state
    int  run(Platform* platform);           // main loop; returns exit code
    void run_for(uint64_t cycles);          // execute ~cycles worth of guest code
    void request_vblank_wait() { vblank_wait_ = true; }
    uint64_t frame_start_cycles = 0, frame_cycles = 1;   // this frame's start and length in CPU cycles
    // The 60 fps switch (a game with fps60 patches, see patches.cfg): the console
    // runs boost times faster (boost x the CPU clocks a frame, so the cel engine's
    // drawing costs a boost-th of a frame too), and the clock the game reads
    // (timers, SampleSystemTime) still keeps real time: clock_extra counts the
    // cycles given beyond it, and clock_cycles() takes them off.
    double boost = 1.0;
    uint64_t clock_extra = 0;
    uint64_t clock_cycles(uint64_t c) const {
        if (boost == 1.0 || c < frame_start_cycles) return c - clock_extra;
        return frame_start_cycles - clock_extra + uint64_t(double(c - frame_start_cycles) / boost);
    }
    bool fps60_on = false;                // the 60 fps switch, this frame
    double work_ms = 0;                   // the PC's time for the last frame's work (paced platforms), ms

    // Save states (savestate.cpp): the whole machine between two frames.
    bool save_state(const std::string& path, std::string& err);
    bool load_state(const std::string& path, std::string& err);
    // The same, in memory (rewind).
    void snapshot(std::vector<uint8_t>& out);
    bool restore(std::vector<uint8_t>& in);

    // HLE registration
    void     register_swi(uint32_t number, std::string name, HleFn fn, bool stub = false);
    uint32_t register_trap(std::string name, HleFn fn, bool stub = false);   // returns guest address
    void     dump_api(const char* path) const;   // every vector and SWI, marked "stub" when only a placeholder
    bool     handle_swi(uint32_t comment, uint32_t pc);
    void     handle_trap(uint32_t addr);

    // Guest-memory allocator for HLE-owned structures (folios, items...).
    uint32_t hle_alloc(uint32_t size, uint32_t align = 4);
    // Copies a small ARM routine (big-endian words) into HLE memory and marks
    // it as code the CPU may run (helpers that call back into the game).
    uint32_t hle_code(const uint32_t* words, size_t count);
    uint32_t hle_code_lo_ = 0, hle_code_hi_ = 0;

    Cpu    cpu;
    Memory mem;
    RuntimeConfig cfg;
    Stats  stats;
    std::unique_ptr<Gfx>   gfx;
    std::unique_ptr<Audio> audio;
    std::unique_ptr<Portfolio> os;
    // problems the log reported (not found, out of memory, unsupported...):
    // line -> (times seen, first frame); for the diagnosis report
    std::map<std::string, std::pair<uint32_t, uint32_t>> problems;
    std::string crash_reason;
    uint64_t screen_hash_ = 0;
    uint32_t screen_change_frame_ = 0;
    bool screen_black_ = false;                        // all of it, when last looked at
    uint32_t pad_state = 0;   // buttons, see input.h
    void record_input(uint32_t frame, uint32_t pad);   // TDORT_RECORD_INPUT
    void stop_input_recording(const char* why);
    uint32_t retry_pc = 0;    // where a blocked OS call resumes: the SWI, or the trap address

    void log(const char* fmt, ...);

private:
    void install_recompiled();
    bool block_valid(uint32_t idx) const;
    void interp_block();
    bool check_pc(uint32_t pc);                    // false = crashed (report written)
    bool repeat_call(uint32_t site, uint32_t a0, uint32_t a1);
    uint64_t recent_calls_[16] = {};
    uint32_t recent_pos_ = 0, frames_ = 0;
public:
    uint32_t frames_watch() const { return frames_; }   // TDORT_WRITE_WATCH log
private:
    void crash(const char* reason, uint32_t pc);

    std::vector<int32_t> lookup_;            // guest word index -> recomp table index, -1 = none

    // Translated programs loaded at run time (LoadProgram, LoadCode).
    struct LoadedModule {
        const ModuleInfo* info = nullptr;
        uint32_t base = 0, size = 0, entry_pc = 0;
        bool active = false;                 // checked and mapped (at its entry point)
        std::vector<int32_t> lookup;         // (pc - base) / 4 -> entry index, -1 = none
        std::string name;
    };
    std::vector<LoadedModule> modules_;
public:
    // A program file was loaded at `base`: if the converter translated it,
    // its blocks run natively once it reaches its entry point.
    bool map_module(const std::string& file_hash, uint32_t base, uint32_t size, uint32_t entry_pc, const std::string& name);
    void unmap_modules(uint32_t lo, uint32_t hi);    // that memory was freed
private:
    void activate_module(LoadedModule& m);
    bool run_module_block(uint32_t pc);
    std::unordered_map<uint32_t, HleEntry> swis_;
    std::vector<HleEntry> traps_;
    std::unordered_set<uint32_t> unknown_swis_, interp_hits_;
    // Interpreted spots in programs loaded at run time, by program file hash:
    // offsets into the program, written to interp_hits.txt as "m <hash> <offset>"
    // so a later conversion translates them too.
    std::map<std::string, std::set<uint32_t>> module_hits_;
public:
    std::unordered_set<uint32_t> io_seen_;
    uint32_t main_code_end = 0;     // end of the main program's code when it is at address 0
private:
    uint32_t image_lo_ = 0, image_hi_ = 0;
    uint32_t hle_heap_ = 0, hle_heap_end_ = 0;
    bool recomp_enabled_ = true;
    bool vblank_wait_ = false;
    // crash detection
    uint32_t ring_[64] = {};
    uint32_t ring_pos_ = 0, zero_run_ = 0, entry_ = 0;
    bool entered_ = false;
public:
    bool crashed = false;
    bool wants_reboot() const;                 // the program ended by restarting the console
    std::string crash_message;
private:
    FILE* logf_ = nullptr;
    // patches.cfg next to the game: patches and cheats (runtime.cpp).
    struct PatchWrite { uint32_t addr = 0; std::vector<uint8_t> expect, bytes; };
    struct GamePatch {
        std::string name;
        bool on = true, every = false, applied = false, refused = false;
        bool fps60 = false;               // part of the 60 fps switch: applied while it is on, undone when off
        double boost = 0;                 // boost=N: console speed with 60 fps on (0: the default, 4)
        uint32_t from_frame = 1;
        std::vector<PatchWrite> writes;
    };
    std::vector<GamePatch> patches_;
    std::unique_ptr<HdTextures> hd_;      // HD texture pack (hd_textures.h)
    void load_patches();
    void apply_patches();
public:
    bool has_fps60_patch() const;
    double fps60_boost() const;           // the most any 60 fps patch asks for (boost=), else 4
    uint32_t new_pictures = 0;            // shown pictures that differed from the one before (games with a 60 fps section)
};



} // namespace tdort
