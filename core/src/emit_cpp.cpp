// emit_cpp.cpp - turns analyzed blocks into C++ source.
//
// Every guest instruction becomes a call, with constant arguments, to the
// handler for its kind in tdort/arm_exec.h (the same code the interpreter
// runs). The kind and the condition are known here, so the generated code
// calls that handler directly instead of the whole decoder: the handlers are
// force-inlined, and the compiler has far less to wade through (Visual Studio
// took 10-30 minutes a game with the decoder inlined at every instruction).
#include <set>
#include <map>
#include "tdort/arm_timing.h"
#include "tdo/recomp.h"
#include "tdort/memory.h"
#include "tdort/arm_isa.h"
#include <cstdio>
#include <filesystem>
#include <fstream>
#include "changed_file.h"

namespace fs = std::filesystem;

namespace tdo {
using tdort::load_be32;

static std::string hex8(uint32_t v) { char b[16]; std::snprintf(b, sizeof b, "%08X", v); return b; }

// An address in generated code: a constant, or for a program loaded at run
// time (a module) an offset from where it was loaded (B, set per call).
static std::string addr(uint32_t a, bool rel) { return rel ? "(B + 0x" + hex8(a) + "u)" : "0x" + hex8(a) + "u"; }

// One guest instruction as a C++ statement that returns when it changes pc.
// With `rel`, pc is an offset from the module's load address.
static std::string emit_insn(uint32_t i, uint32_t pc, bool rel = false) {
    using tdort::Op;
    const std::string I = "0x" + hex8(i) + "u", P = addr(pc, rel);
    const uint32_t cond = tdort::cond_of(i);
    if (cond == 0xF) return "if (exec(c, " + I + ", " + P + ")) return;";   // never-execute space: leave to exec()
    std::string call;
    switch (tdort::classify(i)) {
    case Op::DataProc:   call = "exec_dataproc(c, " + I + ", " + P + ")"; break;
    case Op::Mul:        call = "exec_mul(c, " + I + ")"; break;
    case Op::Swp:        call = "exec_swp(c, " + I + ")"; break;
    case Op::SingleXfer: call = "exec_single(c, " + I + ", " + P + ")"; break;
    case Op::HalfXfer:   call = "exec_half(c, " + I + ", " + P + ")"; break;
    case Op::BlockXfer:  call = "exec_block(c, " + I + ", " + P + ")"; break;
    case Op::Branch: {
        std::string body = "{ ";
        if (i & 0x01000000) body += "c->r[14] = " + addr(pc + 4, rel) + "; ";
        body += "c->r[15] = " + addr(tdort::branch_target(i, pc), rel) + "; return; }";
        return cond == 0xE ? body : "if (cond_pass(c, " + std::to_string(cond) + "u)) " + body;
    }
    default:             return "if (exec(c, " + I + ", " + P + ")) return;";   // MRS, MSR, SWI, undefined
    }
    return cond == 0xE ? "if (" + call + ") return;"
                       : "if (cond_pass(c, " + std::to_string(cond) + "u) && " + call + ") return;";
}

static std::string c_escape(const std::string& s) {
    std::string o;
    for (char ch : s) {
        if (ch == '"' || ch == '\\') { o += '\\'; o += ch; }
        else if ((unsigned char)ch < 0x20) o += ' ';
        else o += ch;
    }
    return o;
}

// Cycles a block takes on an ARM60 (see tdort/arm_timing.h), and the part
// to give back when its last instruction is a conditional jump that was not
// taken (the block then runs to its end).
static tdort::ArmCost block_cost(const tdort::AifImage& img, const Block& b, tdort::ArmCost* refund) {
    tdort::ArmCost sum{}; uint32_t last = 0;
    for (uint32_t k = 0; k < b.count; ++k) {
        last = load_be32(&img.bytes[b.start - img.image_base + 4 * k]);
        sum = sum + tdort::arm_cost(last);
    }
    *refund = {};
    if (b.count && tdort::cond_of(last) != 0xE && tdort::writes_pc(last)) {
        const tdort::ArmCost full = tdort::arm_cost(last), skip = tdort::arm_cost_skipped();
        *refund = {full.si - skip.si, full.n - skip.n};
    }
    return sum;
}

static std::string clocks_expr(tdort::ArmCost c) {
    if (!c.n) return std::to_string(c.si) + "u";
    return std::to_string(c.si) + "u + " + std::to_string(c.n) + "u * c->n_clocks";
}

static std::string cycles_line(const tdort::AifImage& img, const Block& b, tdort::ArmCost* refund) {
    const tdort::ArmCost real = block_cost(img, b, refund);
    return "    c->cycles += c->real_timing ? " + clocks_expr(real) + " : " + std::to_string(b.count) + "u;\n";
}

static std::string refund_line(tdort::ArmCost r) {
    return (r.si || r.n) ? "    if (c->real_timing) c->cycles -= " + clocks_expr(r) + ";\n" : std::string();
}

// fnv1a-32 of a block's instruction words: the runtime compares it with the
// program in memory before running the translated block.
static uint32_t block_check(const tdort::AifImage& img, const Block& b) {
    uint32_t h = 2166136261u;
    for (uint32_t k = 0; k < b.count * 4; ++k) { h ^= img.bytes[b.start - img.image_base + k]; h *= 16777619u; }
    return h;
}

// Programs the game loads at run time: translated once, run wherever they land.
//
// A module block is written relative to its own first instruction (the
// runtime passes that address in Cpu::blk_base), so its C++ depends only on
// its instruction words. Blocks with the same words, in the same program or
// another, share one function. Samurai Shodown has a program for every pair
// of fighters, each with the same engine: without sharing it compiled about
// a million copies of the same blocks.
struct SharedBlocks {
    std::map<std::string, std::string> by_words;     // instruction bytes -> function name
    tdo::ChangedFile o;
    std::string out_dir;
    std::vector<std::string>* files = nullptr;
    uint32_t per = 250, in_file = 0, file_no = 0, count = 0;

    std::string get(const tdort::AifImage& img, const Block& b) {
        const uint32_t off = b.start - img.image_base;
        std::string key(reinterpret_cast<const char*>(&img.bytes[off]), size_t(b.count) * 4);
        auto it = by_words.find(key);
        if (it != by_words.end()) return it->second;
        const std::string name = "tdo_s_" + std::to_string(count++);
        by_words.emplace(std::move(key), name);
        if (!o.is_open() || in_file >= per) {
            if (o.is_open()) o.close();
            const std::string file = "mods_" + std::to_string(file_no++) + ".cpp";
            o.open(fs::u8path(out_dir) / file);
            o << "// Generated by 3DO to PC: blocks of the programs the game loads. Do not edit.\n"
                 "#include \"tdort/arm_exec.h\"\n"
                 "using namespace tdort;\n\n";
            files->push_back(file);
            in_file = 0;
        }
        ++in_file;
        o << "void " << name << "(Cpu* c) {\n";
        o << "    const uint32_t B = c->blk_base;\n";
        tdort::ArmCost refund{};
        o << cycles_line(img, b, &refund);
        for (uint32_t q = 0; q < b.count; ++q) {
            const uint32_t i = load_be32(&img.bytes[off + 4 * q]);
            o << "    " << emit_insn(i, 4 * q, true) << "  // " << disasm(i, off + 4 * q) << "\n";
        }
        o << refund_line(refund);
        o << "    c->r[15] = B + 0x" << hex8(4 * b.count) << "u;\n}\n\n";
        return name;
    }
};

static void emit_module(const ModuleSource& m, size_t k, SharedBlocks& shared, tdo::ChangedFile& t) {
    std::vector<const Block*> blocks;
    for (auto& kv : m.analysis.blocks) blocks.push_back(&kv.second);
    const tdort::AifImage& img = m.image;
    std::vector<std::string> fns;
    fns.reserve(blocks.size());
    for (auto* b : blocks) fns.push_back(shared.get(img, *b));

    // This program's table of blocks, in a file of its own.
    const std::string pre = "tdo_m" + std::to_string(k) + "_";
    const std::string file = "modtab_" + std::to_string(k) + ".cpp";
    tdo::ChangedFile o(fs::u8path(shared.out_dir) / file);
    o << "// Generated by 3DO to PC from " << c_escape(m.name) << ". Do not edit.\n"
         "#include \"tdort/runtime.h\"\n\n";
    std::set<std::string> declared;
    for (auto& f : fns)
        if (declared.insert(f).second) o << "void " << f << "(tdort::Cpu*);\n";
    o << "\nextern const tdort::ModuleEntry " << pre << "entries[] = {\n";
    for (size_t q = 0; q < blocks.size(); ++q)
        o << "    {0x" << hex8(blocks[q]->start - img.image_base) << "u, " << blocks[q]->count * 4 << "u, 0x"
          << hex8(block_check(img, *blocks[q])) << "u, " << fns[q] << "},\n";
    if (blocks.empty()) o << "    {0u, 0u, 0u, nullptr},\n";
    o << "};\n";
    shared.files->push_back(file);
    t << "extern const tdort::ModuleEntry " << pre << "entries[];\n";
}

std::vector<std::string> emit_cpp(const tdort::AifImage& img, const Analysis& a,
                                  const EmitOptions& opt, const std::string& out_dir,
                                  const std::vector<ModuleSource>& modules, EmitStats* stats) {
    std::vector<std::string> files;
    fs::create_directories(fs::u8path(out_dir));
    std::vector<const Block*> blocks;
    for (auto& kv : a.blocks) blocks.push_back(&kv.second);

    const uint32_t per = opt.blocks_per_file ? opt.blocks_per_file : 250;
    for (size_t f = 0, idx = 0; idx < blocks.size() || (f == 0 && blocks.empty()); ++f) {
        if (blocks.empty()) break;
        std::string name = "recomp_" + std::to_string(f) + ".cpp";
        tdo::ChangedFile o(fs::u8path(out_dir) / name);
        o << "// Generated by 3DO to PC. Do not edit: re-run the converter instead.\n"
             "#include \"tdort/arm_exec.h\"\n"
             "using namespace tdort;\n\n";
        for (uint32_t n = 0; n < per && idx < blocks.size(); ++n, ++idx) {
            const Block& b = *blocks[idx];
            o << "// " << disasm(load_be32(&img.bytes[b.start - img.image_base]), b.start) << " ...\n";
            o << "void tdo_b_" << hex8(b.start) << "(Cpu* c) {\n";
            tdort::ArmCost refund{};
            o << cycles_line(img, b, &refund);
            for (uint32_t k = 0; k < b.count; ++k) {
                uint32_t pc = b.start + 4 * k;
                uint32_t i = load_be32(&img.bytes[pc - img.image_base]);
                o << "    " << emit_insn(i, pc) << "  // " << disasm(i, pc) << "\n";
            }
            o << refund_line(refund);
            o << "    c->r[15] = 0x" << hex8(b.start + 4 * b.count) << "u;\n}\n\n";
        }
        files.push_back(name);
    }

    tdo::ChangedFile t(fs::u8path(out_dir) / "recomp_table.cpp");
    t << "// Generated by 3DO to PC.\n#include \"tdort/runtime.h\"\n\n";
    for (auto* b : blocks) t << "void tdo_b_" << hex8(b->start) << "(tdort::Cpu*);\n";
    t << "\nextern \"C\" const tdort::RecompEntry tdort_recomp_table[] = {\n";
    for (auto* b : blocks)
        t << "    {0x" << hex8(b->start) << "u, " << b->count * 4 << "u, tdo_b_" << hex8(b->start) << "},\n";
    if (blocks.empty()) t << "    {0u, 0u, nullptr},\n";
    t << "};\n";
    t << "extern \"C\" const uint32_t tdort_recomp_count = " << blocks.size() << "u;\n";
    t << "extern \"C\" const char tdort_image_hash[] = \"" << tdort::fnv1a64_hex(img.bytes) << "\";\n";
    t << "extern \"C\" const char tdort_game_name[] = \"" << c_escape(opt.game_name) << "\";\n";
    t << "extern \"C\" const uint32_t tdort_image_base = 0x" << hex8(img.image_base) << "u;\n\n";
    {
        SharedBlocks shared;
        shared.out_dir = out_dir; shared.files = &files; shared.per = per;
        size_t total = 0;
        for (size_t k = 0; k < modules.size(); ++k) { emit_module(modules[k], k, shared, t); total += modules[k].analysis.blocks.size(); }
        if (stats) { stats->module_blocks = uint32_t(total); stats->module_unique = shared.count; }
    }
    t << "\nextern \"C\" const tdort::ModuleInfo tdort_modules[] = {\n";
    for (size_t k = 0; k < modules.size(); ++k) {
        const ModuleSource& m = modules[k];
        t << "    {\"" << c_escape(m.name) << "\", \"" << m.file_hash << "\", 0x" << hex8(m.image.entry - m.image.image_base)
          << "u, " << m.analysis.blocks.size() << "u, tdo_m" << k << "_entries},\n";
    }
    if (modules.empty()) t << "    {\"\", \"\", 0u, 0u, nullptr},\n";
    t << "};\n";
    t << "extern \"C\" const uint32_t tdort_module_count = " << modules.size() << "u;\n";
    files.push_back("recomp_table.cpp");
    t.close();
    {   // Sources an earlier conversion left that this one did not write would be
        // built too (the game's CMake globs src/*.cpp). The files written this time
        // stay, so unchanged ones keep their date and are not compiled again.
        const std::set<std::string> keep(files.begin(), files.end());
        std::error_code ec;
        std::vector<fs::path> stale;
        for (auto& e : fs::directory_iterator(fs::u8path(out_dir), ec))
            if (e.path().extension() == ".cpp" && !keep.count(e.path().filename().u8string())) stale.push_back(e.path());
        for (auto& p : stale) fs::remove(p, ec);
    }
    return files;
}

} // namespace tdo
