#include <deque>
#include <iterator>
#include <sstream>
// hle_file.cpp - File folio replacement. Serves the extracted disc (data/)
// through OpenDiskFile + IOReq/DoIO with block-based CMD_READ, CMD_STATUS,
// FILECMD_READDIR and FILECMD_GETPATH.
//
// Paths: "/cd-rom/x", "/<anything>/x" and "$boot/x" all name the disc root;
// relative paths resolve against the current directory. Matching is
// case-insensitive, as on the 3DO.
#include "hle_os.h"
#include "tdort/aif.h"
#include "tdort/host_name.h"
#include <fstream>
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <vector>

namespace fs = std::filesystem;

namespace tdort {

// Each disc request costs the drive a little time of its own besides its
// data (TDORT_CD_REQ_BYTES, default 1024 bytes' worth), and an open is one
// request: the directory block. A task that waited for the drive goes on as
// soon as it is done, so its next request may start up to a frame before the
// frame it is made in (the task can only run again at a frame), when it is
// that task's first request in the frame it was due back. Measured in
// the Opera reference: AI Shougi loads 175 files of one 2 KB block, each with
// an open, at 1.2 frames a file; here each file took 2 frames (an open
// charged 7680 bytes, then the read rounded up to the next frame), the load
// ran 3 s long and the presses after it went another way (now 396 frames,
// the console's 385). TDORT_OLD_REQ_COST=1: no request cost, 7680 bytes an
// open, no cost for whole-file loads, every request starts at its frame.
static bool old_req_cost() { static const bool v = std::getenv("TDORT_OLD_REQ_COST") != nullptr; return v; }
static uint64_t cd_req_bytes() {
    static const uint64_t v = [] { const char* e = std::getenv("TDORT_CD_REQ_BYTES"); return e ? uint64_t(std::strtoull(e, nullptr, 10)) : 1024ull; }();
    return old_req_cost() ? 0 : v;
}


using namespace abi;

static constexpr uint32_t kBlock = 2048;

// A 3DO chunk file starts with a 4-character type and a 32-bit size that
// fits in the file ('SHDR' 000000F4, 'CCB ' 00000050, ...).
static bool looks_chunked(HleItem& f) {
    if (!f.fp || f.file_size < 16) return false;
    uint8_t h[8] = {};
    const long pos = std::ftell(f.fp);
    std::fseek(f.fp, 0, SEEK_SET);
    const size_t got = std::fread(h, 1, 8, f.fp);
    std::fseek(f.fp, pos, SEEK_SET);
    if (got != 8) return false;
    for (int i = 0; i < 4; ++i)
        if (!(std::isalnum(h[i]) || h[i] == ' ' || h[i] == '_')) return false;
    const uint32_t size = load_be32(h + 4);
    return size >= 8 && size <= f.file_size;
}
// Stream structure (filestream.h) fields kept up to date for the guest.
static constexpr uint32_t kStSize = 56, kStBlockSize = 28, kStBlockCount = 32, kStFileLength = 36, kStCursor = 40;

static std::vector<std::string> split(const std::string& p) {
    std::vector<std::string> out;
    std::string cur;
    for (char ch : p) {
        if (ch == '/') { if (!cur.empty()) out.push_back(cur); cur.clear(); }
        else cur += ch;
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

static bool ieq(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (std::tolower((unsigned char)a[i]) != std::tolower((unsigned char)b[i])) return false;
    return true;
}

// Paths as the file folio parses them, plus "{this|that}" alternatives: the
// path is tried with each in turn and the first that names something wins
// (here they used to be taken as part of a name). The failure is kept in
// resolve_err_ as the folio reports it: ER_Fs_BadName for a malformed or
// unknown "$alias" or a name of 32 characters or more, ER_Fs_NotADirectory
// for a path that goes through a file, ER_Fs_NoFile otherwise (all of them
// used to be ER_Fs_NoFile). TDORT_OLD_FILE_RULES=1: no alternatives, always
// ER_Fs_NoFile.
bool Portfolio::old_file_rules() { static const bool v = std::getenv("TDORT_OLD_FILE_RULES") != nullptr; return v; }

bool Portfolio::resolve(const std::string& guest, std::string& host, std::string& normalized, bool& is_dir) const {
    resolve_err_ = kErrFsNoFile;
    const size_t open_b = guest.find('{');
    if (old_file_rules() || open_b == std::string::npos) {
        const bool ok = resolve_one(guest, host, normalized, is_dir);
        if (old_file_rules()) resolve_err_ = kErrFsNoFile;
        return ok;
    }
    const size_t close_b = guest.find('}', open_b);
    if (close_b == std::string::npos) { resolve_err_ = kErrFsBadName; return false; }
    const std::string head = guest.substr(0, open_b), body = guest.substr(open_b + 1, close_b - open_b - 1);
    std::string tail = guest.substr(close_b + 1);
    if (!tail.empty() && tail[0] == '/') tail.erase(0, 1);
    int32_t err = kErrFsNoFile;
    for (size_t i = 0;;) {
        const size_t bar = body.find('|', i);
        const std::string alt = body.substr(i, bar == std::string::npos ? std::string::npos : bar - i);
        std::string candidate = head + alt + (tail.empty() ? std::string() : (alt.empty() || alt.back() == '/' ? "" : "/") + tail);
        if (resolve(candidate, host, normalized, is_dir)) return true;
        err = resolve_err_;
        if (bar == std::string::npos) break;
        i = bar + 1;
    }
    resolve_err_ = err;
    return false;
}

bool Portfolio::resolve_one(const std::string& guest, std::string& host, std::string& normalized, bool& is_dir) const {
    // Path parsing as the file folio does it: "$name" may begin any component
    // and is replaced by the alias's value; a value starting with "/" (as
    // $boot's, "/cd-rom") goes back to the root, as does an empty component
    // ("//"). After the root comes the filesystem name (cd-rom, a volume
    // label), which is skipped. So "$boot/HEGAMES/$boot/HEGAMES/puttmoon.he0"
    // is /cd-rom/HEGAMES/puttmoon.he0 (Putt-Putt Goes to the Moon asks for it).
    // CreateAlias defines aliases; "$boot" (the volume the game booted from)
    // and "$progdir" (the running program's directory, the disc's root for a
    // game) are always there.
    auto alias_value = [&](const std::string& name, std::string& value) {
        std::string key = name;
        for (auto& ch : key) ch = char(std::tolower((unsigned char)ch));
        if (auto it = aliases_.find(key); it != aliases_.end()) { value = it->second; return true; }
        if (key == "boot" || key == "progdir") { value = "/cd-rom"; return true; }
        // The aliases the console's boot program defines before any script
        // runs (STARTOPERA builds $dsp and $aiff on $audio). Carrier: Fortress
        // at Sea opens "$audio/dsp/halfmono8.dsp" itself and quit with code 1
        // when $audio was unknown. TDORT_OLD_SYSTEM_ALIASES=1: not defined.
        static const bool old_sys = std::getenv("TDORT_OLD_SYSTEM_ALIASES") != nullptr;
        if (!old_sys) {
            static const std::pair<const char*, const char*> sys[] = {
                {"audio", "$boot/System/Audio"}, {"folios", "$boot/System/Folios"},
                {"devices", "$boot/System/Devices"}, {"drivers", "$boot/System/Drivers"},
                {"tasks", "$boot/System/Tasks"}, {"scripts", "$boot/System/Scripts"}};
            for (auto& [n, v] : sys)
                if (key == n) { value = v; return true; }
        }
        return false;
    };
    std::vector<std::string> clean;
    std::deque<std::string> todo;
    bool skip_fs_name = false;
    std::string fs_name;                  // the filesystem named after the root ("cd-rom", "NVRAM", ...)
    auto queue = [&](const std::string& text, bool front) {
        // components of text, with "" for the root ("/x" -> "", "x")
        std::vector<std::string> comps;
        size_t i = 0;
        if (!text.empty() && text[0] == '/') { comps.push_back(""); i = 1; }
        while (i <= text.size()) {
            size_t j = text.find('/', i);
            if (j == std::string::npos) j = text.size();
            std::string c = text.substr(i, j - i);
            if (!c.empty()) comps.push_back(c);
            else if (j < text.size() && i > 0) comps.push_back("");   // "//": back to the root
            i = j + 1;
        }
        if (front) todo.insert(todo.begin(), comps.begin(), comps.end());
        else todo.insert(todo.end(), comps.begin(), comps.end());
    };
    if (guest.empty() || (guest[0] != '/' && guest[0] != '$'))
        for (auto& c : split(cwd_ref())) clean.push_back(c);
    queue(guest, false);
    for (int expansions = 0; !todo.empty();) {
        std::string c = todo.front();
        todo.pop_front();
        if (c.empty()) { clean.clear(); skip_fs_name = true; continue; }
        if (c[0] == '$') {
            std::string value;
            if (++expansions > 32 || !alias_value(c.substr(1), value)) { resolve_err_ = kErrFsBadName; return false; }
            queue(value, true);
            continue;
        }
        if (c.size() >= 32) { resolve_err_ = kErrFsBadName; return false; }   // FILESYSTEM_MAX_NAME_LEN
        if (skip_fs_name) { skip_fs_name = false; fs_name = c; continue; }
        if (c == ".") continue;
        if (c == "..") { if (!clean.empty()) clean.pop_back(); continue; }
        // "^" is the root of the filesystem being looked in (the disc), not
        // the parent: Iron Angel changes to a floor's folder and then opens
        // "^/IronManData/cell/startbk.cel". TDORT_OLD_CARET=1: one level up.
        if (c == "^") {
            static const bool old_caret = std::getenv("TDORT_OLD_CARET") != nullptr;
            if (old_caret) { if (!clean.empty()) clean.pop_back(); } else clean.clear();
            continue;
        }
        clean.push_back(c);
    }
    // case-insensitive walk of the host tree, on the disc in the drive
    std::error_code ec;
    auto walk = [&](const fs::path& root, fs::path& found, std::string& norm) {
        fs::path cur = root;
        norm.clear();
        for (auto& comp : clean) {
            fs::path next;
            const std::string stored = encode_host_name(comp);
            if (fs::exists(cur / fs::u8path(stored), ec)) next = cur / fs::u8path(stored);
            else {
                for (auto& de : fs::directory_iterator(cur, ec)) {
                    const std::string n = de.path().filename().u8string();
                    if (ieq(decode_host_name(n), comp) || ieq(n, comp)) { next = de.path(); break; }
                }
            }
            if (next.empty()) {
                if (fs::exists(cur, ec) && !fs::is_directory(cur, ec)) resolve_err_ = kErrFsNotADirectory;
                return false;
            }
            norm += "/" + decode_host_name(next.filename().u8string());
            cur = next;
        }
        if (norm.empty()) norm = "/";
        found = cur;
        return fs::exists(cur, ec);
    };
    fs::path cur;
    // "/NVRAM" itself is the save memory's folder, not the disc: Cyberia opens
    // it to count the free space and its storage manager lists it; given the
    // disc's root, it counted the disc's 12 MB as saves and refused to start
    // ("not enough backup memory"). Files in it go through nvram_path.
    if (ieq(fs_name, "nvram") && !std::getenv("TDORT_OLD_NVRAM_ROOT")) {
        std::string nv;
        nvram_path("/NVRAM/x", nv);       // makes the folder
        const fs::path root = fs::u8path(nv).parent_path();
        if (!walk(root, cur, normalized)) return false;
        normalized = "/NVRAM" + (normalized == "/" ? std::string() : normalized);
        is_dir = fs::is_directory(cur, ec);
        host = cur.u8string();
        return true;
    }
    bool ok = walk(fs::u8path(disc_root()), cur, normalized);
    // A multi-disc game asking for a file that only another disc has: that
    // disc goes in, as when the player swaps discs at the game's prompt.
    if (!ok && !clean.empty())
        for (size_t k = 0; k < discs_.size() && !ok; ++k) {
            if (k == disc_) continue;
            std::string norm;
            if (walk(fs::u8path(discs_[k]), cur, norm)) {
                ok = true;
                normalized = norm;
                disc_ = k;
                rt.log("disc %zu is now in the drive (the game asked for %s)", k + 1, guest.c_str());
            }
        }
    if (!ok) return false;
    is_dir = fs::is_directory(cur, ec);
    host = cur.u8string();
    return true;
}

// F4 in the game window: the next disc goes in (after the last, disc 1 again).
void Portfolio::next_disc() {
    disc_root();
    if (discs_.size() < 2) return;
    disc_ = (disc_ + 1) % discs_.size();
    rt.log("disc %zu is now in the drive (F4)", disc_ + 1);
}

// The disc in the drive: data for disc 1, data_disc2, data_disc3, ... beside it.
const std::string& Portfolio::disc_root() const {
    if (discs_.empty()) {
        discs_.push_back(rt.cfg.data_dir);
        const fs::path base = fs::u8path(rt.cfg.data_dir);
        std::error_code ec;
        for (int k = 2; k <= 9; ++k) {
            const fs::path d = base.parent_path() / fs::u8path(base.filename().u8string() + "_disc" + std::to_string(k));
            if (!fs::is_directory(d, ec)) break;
            discs_.push_back(d.u8string());
        }
        if (discs_.size() > 1) rt.log("multi-disc game: %zu discs", discs_.size());
    }
    return discs_[disc_];
}

// A DirectoryEntry for a host file or folder (what FILECMD_READDIR and
// ReadDirectory return).
void Portfolio::fill_dir_entry(const std::string& host, uint32_t index, uint8_t* e) {
    std::memset(e, 0, direntry::Size);
    std::error_code ec;
    const fs::path p = fs::u8path(host);
    auto put = [&](uint32_t off, uint32_t v) { store_be32(e + off, v); };
    const bool dir = fs::is_directory(p, ec);
    const uint64_t bytes = dir ? 0 : fs::file_size(p, ec);
    put(direntry::Flags, dir ? 0x07 : 0x02);
    put(direntry::UniqueId, index);
    std::memcpy(e + direntry::Type, dir ? "*dir" : "    ", 4);
    // NVRAM files use 1-byte blocks, as their FileStatus says. Pro Yakyuu
    // Virtual Stadium sizes the buffer for its save from the entry's block
    // count: with disc-sized blocks its 16928-byte save was 9 blocks, the game
    // took 9 bytes for its team table, wrote 1 KB there over the stack of its
    // timer thread, and that thread jumped into garbage after the first save.
    // TDORT_OLD_NVRAM_BLOCKS=1: 2048-byte blocks here too.
    static const bool old_blocks = std::getenv("TDORT_OLD_NVRAM_BLOCKS") != nullptr;
    const bool nvram = !old_blocks && !dir && ieq(p.parent_path().filename().u8string(), "nvram");
    const uint32_t bs = nvram ? 1u : kBlock;
    put(direntry::BlockSize, bs);
    put(direntry::ByteCount, uint32_t(bytes));
    put(direntry::BlockCount, uint32_t((bytes + bs - 1) / bs));
    put(direntry::Burst, 1);
    put(direntry::AvatarCount, 1);
    const std::string nm = decode_host_name(p.filename().u8string()).substr(0, direntry::FileNameLen - 1);
    std::memcpy(e + direntry::FileName, nm.data(), nm.size());
}

// NVRAM (the 3DO's battery-backed save memory) is a writable folder "nvram"
// next to the game's data folder. Files there use 1-byte blocks.
bool Portfolio::nvram_path(const std::string& guest, std::string& host) const {
    std::string p = guest;
    if (p.size() < 7 || !ieq(p.substr(0, 7), "/nvram/")) return false;
    std::string name = p.substr(7);
    for (auto& ch : name) if (ch == '/') ch = '_';
    name = encode_host_name(name);
    std::error_code ec;
    fs::path dir = fs::u8path(rt.cfg.data_dir).parent_path() / "nvram";
    if (fs::u8path(rt.cfg.data_dir).parent_path().empty()) dir = fs::u8path("nvram");
    fs::create_directories(dir, ec);
    // case-insensitive match against existing files
    for (auto& de : fs::directory_iterator(dir, ec))
        if (ieq(de.path().filename().u8string(), name)) { host = de.path().u8string(); return true; }
    host = (dir / fs::u8path(name)).u8string();
    return true;
}

int32_t Portfolio::create_nvram_file(const std::string& path) {
    std::string host;
    if (!nvram_path(path, host)) return kErrNotSupported;
    if (FILE* f = std::fopen(host.c_str(), "ab")) std::fclose(f);
    else return kErrNotSupported;
    rt.log("NVRAM: created %s", path.c_str());
    return open_file(path, "");
}

int32_t Portfolio::delete_nvram_file(const std::string& path) {
    std::string host;
    if (!nvram_path(path, host)) return kErrNotSupported;
    std::error_code ec;
    // A file the game still has open: Windows refuses to delete an open file
    // (Linux doesn't), so the open handles are closed first; the items stay,
    // as on the console, and read as empty. Psychic Detective writes a test
    // file to save memory, deletes it while open, and quit on the error.
    if (!std::getenv("TDORT_OLD_NVRAM_DELETE"))
        for (HleItem& f : items_) {
            if (f.kind == ItemKind::File && f.fp && f.host_path == host) { std::fclose(f.fp); f.fp = nullptr; f.file_size = 0; }
        }
    if (!fs::remove(fs::u8path(host), ec)) return kErrFsNoFile;
    rt.log("NVRAM: deleted %s", path.c_str());
    return 0;
}

int32_t Portfolio::open_file(const std::string& path, const std::string& base_dir) {
    std::string nv;
    if (nvram_path(path, nv)) {
        std::error_code ec;
        if (!fs::exists(fs::u8path(nv), ec)) { rt.log("OpenDiskFile(\"%s\"): not found (NVRAM)", path.c_str()); return kErrFsNoFile; }
        HleItem& f = new_item(ItemKind::File, kSubsysFile, kNodeFile, device::Size, decode_host_name(fs::u8path(nv).filename().u8string()));
        f.guest_path = path; f.host_path = nv; f.writable = true; f.block_size = 1;
        f.file_size = fs::file_size(fs::u8path(nv), ec);
#if defined(_WIN32)
        f.fp = _wfopen(fs::u8path(nv).wstring().c_str(), L"r+b");
#else
        f.fp = std::fopen(nv.c_str(), "r+b");
#endif
        return f.num;
    }
    const std::string saved = cwd_ref();
    if (!base_dir.empty()) cwd_ref() = base_dir;
    std::string host, norm;
    bool dir = false;
    bool ok = resolve(path, host, norm, dir);
    cwd_ref() = saved;
    if (!ok) { rt.log("OpenDiskFile(\"%s\"): not found", path.c_str()); return resolve_err_ ? resolve_err_ : kErrFsNoFile; }

    HleItem& f = new_item(ItemKind::File, kSubsysFile, kNodeFile, device::Size, fs::u8path(norm).filename().u8string());
    f.guest_path = norm;
    f.host_path = host;
    f.is_dir = dir;
    std::error_code ec;
    f.file_size = dir ? 0 : fs::file_size(fs::u8path(host), ec);
    if (!dir) {
#if defined(_WIN32)
        f.fp = _wfopen(fs::u8path(host).wstring().c_str(), L"rb");
#else
        f.fp = std::fopen(host.c_str(), "rb");
#endif
        cd_open_cost();
    }
    if (rt.cfg.trace) rt.log("OpenDiskFile(\"%s\") -> %d (%s, %llu bytes)", path.c_str(), f.num, norm.c_str(),
                             (unsigned long long)f.file_size);
    return f.num;
}

// The boot scripts a 3DO runs before the game: the system's STARTOPERA, then
// the game's own AppStartup. Their "alias name value" lines define the "$name"
// shortcuts games use: Burning Soldier finds its fonts through "$genki", which
// only its AppStartup defines. The rest of the scripts (starting daemons and
// folios) is the runtime's own business. A value may give alternatives,
// "{/rom2/x|$boot/x}": the one on the disc is taken. "^" is the game's folder.
void Portfolio::load_boot_aliases() {
    auto load = [this](const fs::path& script) {
        std::ifstream in(script, std::ios::binary);
        if (!in) return;
        std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        for (auto& ch : text) if (ch == '\r') ch = '\n';
        std::istringstream lines(text);
        std::string line;
        while (std::getline(lines, line)) {
            if (auto h = line.find('#'); h != std::string::npos) line.erase(h);
            std::istringstream w(line);
            std::string cmd, name, value;
            if (!(w >> cmd >> name >> value)) continue;
            for (auto& ch : cmd) ch = char(std::tolower((unsigned char)ch));
            if (cmd != "alias") continue;
            if (value.size() > 2 && value.front() == '{' && value.back() == '}') {
                std::string body = value.substr(1, value.size() - 2), pick;
                std::istringstream alts(body);
                std::string alt;
                while (std::getline(alts, alt, '|'))
                    if (pick.empty() && (alt[0] == '$' || alt[0] == '^')) pick = alt;
                if (pick.empty()) { std::istringstream a2(body); std::getline(a2, pick, '|'); }
                value = pick;
            }
            if (!value.empty() && value[0] == '^') value = "$boot" + value.substr(1);
            if (!value.empty() && value.back() == '/' && value.size() > 1) value.pop_back();
            std::string key = name;
            for (auto& ch : key) ch = char(std::tolower((unsigned char)ch));
            aliases_[key] = value;
            rt.log("boot alias $%s = %s (%s)", key.c_str(), value.c_str(), script.filename().string().c_str());
        }
    };
    const fs::path root = fs::u8path(disc_root());
    // Names on the disc may differ in case.
    auto find_ci = [](const fs::path& dir, const std::vector<std::string>& parts) -> fs::path {
        fs::path cur = dir;
        for (const std::string& want : parts) {
            std::error_code ec; bool found = false;
            for (auto& e : fs::directory_iterator(cur, ec)) {
                std::string n = e.path().filename().string(), a = n, b = want;
                for (auto& ch : a) ch = char(std::tolower((unsigned char)ch));
                for (auto& ch : b) ch = char(std::tolower((unsigned char)ch));
                if (a == b) { cur = e.path(); found = true; break; }
            }
            if (!found) return {};
        }
        return cur;
    };
    if (fs::path p = find_ci(root, {"System", "Scripts", "STARTOPERA"}); !p.empty()) load(p);
    if (fs::path p = find_ci(root, {"AppStartup"}); !p.empty()) load(p);
}

void Portfolio::install_file() {
    load_boot_aliases();
    // The File folio. Vector -6 is LoadProgramPrio(char *cmdline, int32 prio)
    // (identified from Gex launching its movie player). Running a second
    // executable is not supported yet: report it and fail, so games skip it
    // (typically intro movies).
    std::map<int32_t, HleFn> fv;
    // Vector -5 is LoadProgram(char *cmdline): the same thing at the
    // caller's own priority (Slam 'n Jam '95 calls it at start-up, then waits for
    // SIGF_DEADTASK).
    auto load_program = [this](const char* fn, int32_t prio) {
        std::string cmd = rstr(arg(0));
        std::string prog = cmd.substr(0, cmd.find(' '));
        std::string host, norm; bool dir = false;
        bool exists = resolve(prog, host, norm, dir) && !dir;
        // System utilities from the disc's System folder (lmadm, which sets up
        // the save memory, and the like) are the OS's job, done by the runtime
        // itself: they are reported as finished and not run.
        bool system_tool = false;
        if (exists) {
            std::error_code ec;
            fs::path rel = fs::relative(fs::u8path(host), fs::u8path(disc_root()), ec);
            if (!ec && !rel.empty()) {
                std::string first = rel.begin()->string();
                for (auto& ch : first) ch = char(std::tolower((unsigned char)ch));
                system_tool = first == "system";
            }
        }
        if (system_tool) exists = false;
        // Report success with a task that has already finished: the caller
        // gets the usual "child task died" signal and carries on (for Gex:
        // past its intro movies).
        if (exists) {
            std::string why;
            int32_t t = start_program(cmd, host, prio, why);
            if (t > 0) {
                // LoadProgram starts the program in the directory its file is
                // in (FILETASK_TAG_CURRENTDIRECTORY), not its creator's.
                // Lemmings changes to /CD-ROM/LemmingsData, then starts its
                // movie players from the disc's root folder, which open
                // LogoEA.str and Intro.Film there by bare name.
                if (!std::getenv("TDORT_OLD_PROGRAM_CWD"))
                    if (HleTask* nt = task_by_item(t)) {
                        const size_t slash = norm.find_last_of('/');
                        nt->cwd = (slash == std::string::npos || slash == 0) ? std::string() : norm.substr(0, slash);
                    }
                c.r[0] = uint32_t(t);
                // The program comes off the disc first: its loader waits for
                // the drive, and the program starts when it has been read.
                // Meanwhile the other tasks run, as on the console. Oceans
                // Below: Displayenator starts its helper CelThread (priority
                // 90) and later signals it with the signal bit the helper
                // gets on its first line; on the console the helper runs
                // while LaunchMe loads WhiNG and Filminator from the disc,
                // here the loads were instant, the helper never ran, the bit
                // was still 0 and every thread ended up waiting.
                // TDORT_OLD_PROGLOAD=1: programs load at once.
                static const bool old_pl = std::getenv("TDORT_OLD_PROGLOAD") != nullptr;
                std::error_code fec;
                const auto fsize = std::filesystem::file_size(std::filesystem::u8path(host), fec);
                if (!old_pl && !fec)
                    if (const uint32_t due = cd_load_due(uint32_t(fsize), cmd)) {
                        if (HleTask* nt = task_by_item(t)) { nt->st = HleTask::St::Sleeping; nt->wake_frame = due; }
                        sleep_until(due);
                    }
                return;
            }
            rt.log("%s(\"%s\"): cannot run it here (%s)", fn, cmd.c_str(), why.c_str());
        }
        rt.log("%s(\"%s\", %d): %s; not run, reported as finished", fn, cmd.c_str(), prio,
               system_tool ? "a system utility the runtime replaces" : exists ? "found on disc but could not start" : "not on disc");
        // Behave like a program that starts and exits a moment later: the
        // task item exists now (games wait for it to appear), and a few
        // frames later it is gone and the parent gets SIGF_DEADTASK (games
        // wait for that too).
        HleItem& t = new_item(ItemKind::Generic, kSubsysKernel, kNodeTask, task::Size, prog);
        phantom_children_.push_back({t.num, cur().item, frame_no_ + 3});
        c.r[0] = uint32_t(t.num);
    };
    fv[-5] = [load_program](Cpu*) { load_program("LoadProgram", -1); };
    rt.register_swi(kFileSwi + 2, "FileDaemonInternals", [this](Cpu*) { c.r[0] = uint32_t(kErrNotSupported); });
    rt.register_swi(kFileSwi + 3, "File SWI 3", [this](Cpu*) { c.r[0] = uint32_t(kErrNotSupported); });       // unused by the OS
    rt.register_swi(kFileSwi + 12, "LoadOverlay", [this](Cpu*) { c.r[0] = uint32_t(kErrNotSupported); });
    rt.register_swi(kFileSwi + 14, "CreateLink", [this](Cpu*) { c.r[0] = uint32_t(kErrNotSupported); });       // the disc is read-only

    // ---- code modules: LoadCode / ExecuteAsSubroutine / ExecuteAsThread / UnloadCode
    // LoadCode(path, CodeHandle *code): the AIF file in memory, 16 bytes in
    // (the allocation size in front, for UnloadCode). The handle is the image.
    fv[-11] = [this](Cpu*) {
        const std::string path = rstr(arg(0));
        const uint32_t out = arg(1);
        std::string host, norm; bool dir = false;
        if (!resolve(path, host, norm, dir) || dir) { rt.log("LoadCode(\"%s\"): not found", path.c_str()); c.r[0] = uint32_t(dir ? kErrFsNoFile : resolve_err_); return; }
        std::ifstream f(fs::u8path(host), std::ios::binary);
        std::vector<uint8_t> file((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        AifImage img; std::string why;
        if (!parse_aif(file, img, why)) { rt.log("LoadCode(\"%s\"): %s", path.c_str(), why.c_str()); c.r[0] = uint32_t(kErrNotSupported); return; }
        const uint64_t need = std::max<uint64_t>(img.load_size(), uint64_t(img.ro_size) + img.rw_size + img.zi_size) + 64;
        const uint32_t total = uint32_t(need) + 16;
        const uint32_t mem = alloc(total, kMemFromTop);
        if (!mem) { c.r[0] = uint32_t(kErrNoMem); return; }
        w32(mem, total);
        const uint32_t code = mem + 16;
        rt.mem.write_block(code, img.bytes.data(), img.load_size());
        if (out) w32(out, code);
        const bool translated = rt.map_module(fnv1a64_hex(file), code, img.load_size(), code + (img.entry - img.image_base), path);
        rt.log("LoadCode(\"%s\") -> %08X (%u bytes)%s", path.c_str(), code, img.load_size(), translated ? ", translated" : "");
        c.r[0] = 0;
    };
    // UnloadCode(code)
    fv[-12] = [this](Cpu*) {
        if (arg(0)) { rt.unmap_modules(arg(0), arg(0) + r32(arg(0) - 16)); free_mem(arg(0) - 16); }
        c.r[0] = 0;
    };
    // ExecuteAsSubroutine(code, argc, argv) -> main()'s result. As the OS does:
    // the AIF header's exit instruction becomes "ldmfd sp!, {r1-r12, r14, r15}",
    // those registers are pushed, and the module runs from its header; when
    // its main() returns, the caller continues with main()'s result in r0.
    fv[-13] = [this](Cpu*) {
        const uint32_t code = arg(0), argc = arg(1), argv = arg(2);
        if (!code) { c.r[0] = uint32_t(kErrNoMem); return; }
        w32(code + 0x10, 0xE8BDDFFEu);
        const uint32_t ret = c.r[14];
        uint32_t sp = c.r[13] - 14 * 4;
        for (int r = 1; r <= 12; ++r) w32(sp + uint32_t((r - 1) * 4), c.r[r]);
        w32(sp + 48, ret);                // r14
        w32(sp + 52, ret);                // r15: back to the caller
        c.r[13] = sp;
        // As the file folio enters a module: r0 = the code, r1/r2 = argc/argv,
        // and r5/r6/r7 = argc, argv and KernelBase, which the module's start-up
        // code (like a program's) takes them from. Immercenary's Cinepak
        // module crashed without KernelBase.
        c.r[0] = code; c.r[1] = argc; c.r[2] = argv;
        c.r[kRegArgc] = argc; c.r[kRegArgv] = argv; c.r[kRegKernelBase] = kbase_;
        c.r[15] = code;
    };
    // ExecuteAsThread(code, argc, argv, name, priority): the module as a
    // thread of this task, with the stack size from its 3DO header. The name
    // is the fourth argument (r3) and only the priority is on the stack; the
    // thread enters the module like ExecuteAsSubroutine (KernelBase in r7):
    // F1GP's tsp_f1 module jumped to 0 without it. TDORT_OLD_EXEC_THREAD=1:
    // the name and priority from the stack, and no KernelBase.
    fv[-14] = [this](Cpu*) {
        const uint32_t code = arg(0);
        if (!code) { c.r[0] = uint32_t(kErrNoMem); return; }
        const bool old = old_exec_thread();
        const uint32_t name_p = old ? r32(c.r[13]) : arg(3);
        const int32_t prio = int32_t(old ? r32(c.r[13] + 4) : r32(c.r[13]));
        uint32_t stack = r32(code + 128 + 40);          // _3DOBinHeader._3DO_Stack
        if (stack < 1024 || stack > 1024 * 1024) stack = 4096;
        const uint32_t tags = alloc(5 * 8, 0);
        if (!tags) { c.r[0] = uint32_t(kErrNoMem); return; }
        const uint32_t tv[10] = {10 /*PC*/, code, 12 /*stack size*/, stack, 13 /*argc*/, arg(1), 14 /*argp*/, arg(2), 0, 0};
        for (int i = 0; i < 10; ++i) w32(tags + uint32_t(i * 4), tv[i]);
        const uint8_t pri = uint8_t(prio <= 0 ? cur().pri : std::min(prio, 254));
        c.r[0] = uint32_t(create_task(name_p ? rstr(name_p) : "thread", tags, pri, true));
        free_mem(tags);
    };

    // Directories (directory.h): OpenDirectoryPath / OpenDirectoryItem return
    // a Directory handle; ReadDirectory fills a DirectoryEntry per call, then
    // fails at the end. Slam 'n Jam lists /NVRAM/ to find its save file.
    auto open_dir = [this](const std::string& guest, const std::string& host_in) -> uint32_t {
        std::string host = host_in;
        if (host.empty()) {
            std::string norm; bool dir = false;
            if (nvram_path(guest, host)) host = fs::u8path(host).parent_path().u8string() + (guest.size() > 7 && guest.back() != '/' ? "/" + fs::u8path(host).filename().u8string() : "");
            else if (!resolve(guest, host, norm, dir) || !dir) { rt.log("OpenDirectory(\"%s\"): not found", guest.c_str()); return 0; }
        }
        std::error_code ec;
        std::vector<std::string> ents;
        for (auto& de : fs::directory_iterator(fs::u8path(host), ec)) ents.push_back(de.path().u8string());
        std::sort(ents.begin(), ents.end());
        const uint32_t d = alloc(64, kMemFromTop);
        if (!d) return 0;
        for (uint32_t k = 0; k < 64; k += 4) w32(d + k, 0);
        dirs_[d] = {ents, 0};
        rt.log("OpenDirectory(\"%s\") -> %08X, %zu entries", guest.c_str(), d, ents.size());
        return d;
    };
    fv[-8] = [this, open_dir](Cpu*) { c.r[0] = open_dir(rstr(arg(0)), ""); };           // OpenDirectoryPath(path)
    fv[-7] = [this, open_dir](Cpu*) {                                                   // OpenDirectoryItem(file item)
        HleItem* f = item(int32_t(arg(0)));
        c.r[0] = f && f->is_dir ? open_dir(f->guest_path, f->host_path) : 0;
    };
    fv[-9] = [this](Cpu*) {                                                             // ReadDirectory(dir, entry)
        auto it = dirs_.find(arg(0));
        if (it == dirs_.end()) { c.r[0] = uint32_t(kErrBadPtr); return; }
        auto& d = it->second;
        // The end of a directory is the file folio's "no such file", as on the
        // console (with TDORT_OLD_ERROR_CODES, the generic end-of-file code).
        if (d.next >= d.entries.size()) { c.r[0] = uint32_t(old_error_codes() ? kErrEof : kErrFsNoFile); return; }
        uint8_t e[direntry::Size];
        fill_dir_entry(d.entries[d.next], uint32_t(d.next + 1), e);
        ++d.next;
        if (guest_range_ok(arg(1), direntry::Size)) rt.mem.write_block(arg(1), e, direntry::Size);
        c.r[0] = 0;
    };
    fv[-10] = [this](Cpu*) {                                                            // CloseDirectory(dir)
        if (dirs_.erase(arg(0))) free_mem(arg(0));
        c.r[0] = 0;
    };

    // Byte streams over disc files (filestream.h): Real Pinball reads its
    // table descriptions (zeus.dat.N) this way. The guest gets a Stream
    // structure whose position and length fields are kept up to date.
    fv[-1] = [this](Cpu*) {                                  // OpenDiskStream(name, bufferSize)
        const std::string path = rstr(arg(0));
        std::string host, norm; bool dir = false;
        if (!resolve(path, host, norm, dir) || dir) {
            rt.log("OpenDiskStream(\"%s\"): not found", path.c_str());
            c.r[0] = 0; return;
        }
        FILE* fp = std::fopen(host.c_str(), "rb");
        if (!fp) { c.r[0] = 0; return; }
        std::fseek(fp, 0, SEEK_END);
        const long size = std::ftell(fp);
        std::fseek(fp, 0, SEEK_SET);
        const uint32_t st = alloc(kStSize, kMemFromTop);
        if (!st) { std::fclose(fp); c.r[0] = 0; return; }
        for (uint32_t k = 0; k < kStSize; k += 4) w32(st + k, 0);
        w32(st + kStBlockSize, kBlock);
        w32(st + kStBlockCount, uint32_t((size + kBlock - 1) / kBlock));
        w32(st + kStFileLength, uint32_t(size));
        streams_[st] = {fp, uint32_t(size), 0, host};
        streams_[st].buf_size = arg(1); streams_[st].ahead_frame = frame_no_;
        // The Stream's first word is its open file (st_OpenFile), as the file
        // folio fills it. Theo the Dinosaur (a Director player) reads its
        // resources by making its own read requests to that file: with 0
        // there each request was refused ("bad device item 0"), every read
        // failed, and it quit with an error at start. TDORT_OLD_STREAM_FILE=1:
        // left 0, as before.
        // Opening that file is the stream's one disc open (its drive time is
        // counted there, not twice).
        static const bool old_file = std::getenv("TDORT_OLD_STREAM_FILE") != nullptr;
        int32_t fi = 0;
        if (!old_file && (fi = open_file(path, "")) > 0) { w32(st, uint32_t(fi)); streams_[st].file = fi; }
        else cd_open_cost();
        rt.log("OpenDiskStream(\"%s\") -> %08X (%ld bytes)", path.c_str(), st, size);
        c.r[0] = st;
        cd_wait_drive();
    };
    fv[-2] = [this](Cpu*) {                                  // ReadDiskStream(stream, buffer, nBytes)
        auto it = streams_.find(arg(0));
        if (it == streams_.end()) { c.r[0] = uint32_t(kErrBadPtr); return; }
        auto& s = it->second;
        const uint32_t buf = arg(1);
        uint32_t n = std::min<uint32_t>(arg(2), s.size > s.pos ? s.size - s.pos : 0);
        if (!guest_range_ok(buf, n)) { c.r[0] = uint32_t(kErrBadPtr); return; }
        // A stream whose file couldn't be opened again after a loaded save
        // reads nothing, instead of crashing the game.
        if (!s.fp) { c.r[0] = 0; return; }
        std::vector<uint8_t> tmp(n);
        std::fseek(s.fp, long(s.pos), SEEK_SET);
        n = uint32_t(std::fread(tmp.data(), 1, n, s.fp));
        rt.mem.write_block(buf, tmp.data(), n);
        static const bool dbg = std::getenv("TDORT_DEBUG_IO") != nullptr;
        if (dbg) rt.log("ReadDiskStream(%08X %s, %08X, %u) at %u -> %u", arg(0), s.path.c_str(), buf, arg(2), s.pos, n);
        s.pos += n;
        w32(arg(0) + kStCursor, s.pos);
        c.r[0] = n;
        // The folio's own work: it copies the data out of the stream's buffer
        // (1.3 clocks a byte) and asks the drive to refill each block used
        // (about 12,600 clocks), as timed on the reference emulator with Theme
        // Park. TDORT_OLD_STREAM_COST=1: a stream read costs a flat 200 clocks.
        static const bool old_cost = std::getenv("TDORT_OLD_STREAM_COST") != nullptr;
        if (!old_cost && c.real_timing)
            c.cycles += 220 + uint64_t(n) * 13 / 10 + 12600ull * std::min<uint64_t>(n, kBlock) / kBlock;
        // The bytes come off the disc: the caller waits for the drive, as a
        // synchronous read does (cd_load_wait). Escape from Monster Manor loads
        // each level (about 1 MB) through disk streams; that took no time
        // here, so its levels opened 3.8 s sooner than on the console and a
        // replayed walk began 3.8 s earlier in the level (the comparison
        // video's two players ended up in different rooms).
        // TDORT_OLD_STREAM_WAIT=1: stream reads are instant, as before.
        static const bool old_wait = std::getenv("TDORT_OLD_STREAM_WAIT") != nullptr;
        // The folio reads ahead into the stream's buffer while the game does
        // other work, so a read waits only for what the drive hasn't brought in
        // yet. Theme Park's intro film goes through a 128 KB stream: waiting for
        // every picture's bytes, it loaded each one in 33 ms where the console
        // takes 12 to 18. TDORT_OLD_STREAM_AHEAD=1: every read waits for all its bytes.
        static const bool old_ahead = std::getenv("TDORT_OLD_STREAM_AHEAD") != nullptr;
        if (!old_wait && n && !old_ahead && s.buf_size >= kBlock && disc_can_wait()) {
            static const uint32_t cd_bpf = [] { const char* e = std::getenv("TDORT_CD_SPEED"); return e ? uint32_t(std::strtoul(e, nullptr, 10)) : 5120u; }();
            const uint64_t from = s.pos - n, to = s.pos;
            if (s.ahead < from || s.ahead > from + s.buf_size) s.ahead = from, s.ahead_frame = frame_no_;
            const uint64_t cap = from + s.buf_size;
            if (cd_bpf) {
                s.ahead = std::min<uint64_t>(cap, s.ahead + uint64_t(frame_no_ > s.ahead_frame ? frame_no_ - s.ahead_frame : 0) * cd_bpf);
                s.ahead_frame = std::max(s.ahead_frame, frame_no_);
                if (to > s.ahead + cd_bpf) {
                    const uint32_t due = s.ahead_frame + uint32_t((to - s.ahead + cd_bpf - 1) / cd_bpf);
                    s.ahead = to; s.ahead_frame = due;
                    sleep_until(due);
                } else s.ahead = std::max<uint64_t>(s.ahead, to);
            }
        }
        else if (!old_wait && n) cd_load_wait(n, s.path);
    };
    fv[-3] = [this](Cpu*) {                                  // SeekDiskStream(stream, offset, origin)
        auto it = streams_.find(arg(0));
        if (it == streams_.end()) { c.r[0] = uint32_t(kErrBadPtr); return; }
        auto& s = it->second;
        const int32_t off = int32_t(arg(1));
        int64_t base = arg(2) == 2 ? int64_t(s.pos) : arg(2) == 3 ? int64_t(s.size) : 0;   // 1 SET, 2 CUR, 3 END
        const int64_t np = base + off;
        if (np < 0 || np > int64_t(s.size)) { c.r[0] = uint32_t(kErrBadPtr); return; }
        s.pos = uint32_t(np);
        static const bool dbg = std::getenv("TDORT_DEBUG_IO") != nullptr;
        if (dbg) rt.log("SeekDiskStream(%08X, %d, %u) -> %u", arg(0), off, arg(2), s.pos);
        w32(arg(0) + kStCursor, s.pos);
        c.r[0] = s.pos;
    };
    fv[-4] = [this](Cpu*) {                                  // CloseDiskStream(stream)
        auto it = streams_.find(arg(0));
        if (it != streams_.end()) {
            if (it->second.file > 0) delete_item(it->second.file);
            std::fclose(it->second.fp); free_mem(it->first); streams_.erase(it);
        }
        c.r[0] = 0;
    };
    fv[-6] = [this, load_program](Cpu*) { load_program("LoadProgramPrio", int32_t(arg(1))); };
    make_folio("File", kSubsysFile, 128, fv);

    auto F = [this](uint32_t n, const char* name, HleFn fn) { rt.register_swi(kFileSwi + n, name, std::move(fn)); };
    F(kOpenDiskFile, "OpenDiskFile", [this](Cpu*) { c.r[0] = uint32_t(open_file(rstr(arg(0)), "")); if (int32_t(c.r[0]) > 0) cd_wait_drive(); });
    F(kOpenDiskFileInDir, "OpenDiskFileInDir", [this](Cpu*) {
        HleItem* d = item(int32_t(arg(0)));
        if (!d || d->kind != ItemKind::File) { c.r[0] = uint32_t(kErrBadItem); return; }
        c.r[0] = uint32_t(open_file(rstr(arg(1)), d->guest_path));
        if (int32_t(c.r[0]) > 0) cd_wait_drive();
    });
    F(kCloseDiskFile, "CloseDiskFile", [this](Cpu*) { c.r[0] = uint32_t(delete_item(int32_t(arg(0)))); });
    F(kCreateFile, "CreateFile", [this](Cpu*) {
        std::string p = rstr(arg(0));
        std::string host;
        if (nvram_path(p, host)) { c.r[0] = uint32_t(create_nvram_file(p)); return; }
        stub("CreateFile(" + p + ") on the read-only disc", uint32_t(kErrNotSupported));
    });
    F(kDeleteFile, "DeleteFile", [this](Cpu*) {
        std::string p = rstr(arg(0));
        std::string host;
        if (nvram_path(p, host)) { c.r[0] = uint32_t(delete_nvram_file(p)); return; }
        stub("DeleteFile(" + p + ") on the read-only disc", uint32_t(kErrNotSupported));
    });
    F(kCreateAlias, "CreateAlias", [this](Cpu*) {
        // CreateAlias(name, value): "$name" in later paths expands to value.
        std::string name = rstr(arg(0)), value = rstr(arg(1));
        if (!name.empty() && name[0] == '$') name.erase(0, 1);
        std::string key = name;
        for (auto& ch : key) ch = char(std::tolower((unsigned char)ch));
        if (key.empty()) { c.r[0] = uint32_t(kErrBadPtr); return; }
        aliases_[key] = value;
        HleItem& a = new_item(ItemKind::Generic, kSubsysFile, kNodeFile, 32, "$" + name);
        rt.log("CreateAlias(\"%s\", \"%s\") -> item %d", name.c_str(), value.c_str(), a.num);
        c.r[0] = uint32_t(a.num);
    });
    F(kChangeDirectory, "ChangeDirectory", [this](Cpu*) {
        std::string host, norm; bool dir = false;
        // ChangeDirectory: a path to a file is ER_Fs_NotADirectory, as in the folio.
        if (!resolve(rstr(arg(0)), host, norm, dir)) { c.r[0] = uint32_t(resolve_err_); return; }
        if (!dir) { c.r[0] = uint32_t(old_file_rules() ? kErrFsNoFile : kErrFsNotADirectory); return; }
        cwd_ref() = norm == "/" ? "" : norm;
        c.r[0] = uint32_t(open_file(norm.empty() ? "/cd-rom" : "/cd-rom" + norm, ""));
    });
    F(kGetDirectory, "GetDirectory", [this](Cpu*) {
        std::string p = "/cd-rom" + cwd_ref();
        uint32_t buf = arg(0), len = arg(1);
        if (buf && len) {
            uint32_t n = std::min<uint32_t>(uint32_t(p.size()), len - 1);
            if (guest_range_ok(buf, n + 1)) { rt.mem.write_block(buf, p.data(), n); w8(buf + n, 0); }
        }
        c.r[0] = uint32_t(open_file(p, ""));
    });
    for (auto [n, name] : std::vector<std::pair<uint32_t, const char*>>{
             {kMountFileSystem, "MountFileSystem"}, {kMountMacFileSystem, "MountMacFileSystem"},
             {kDismountFileSystem, "DismountFileSystem"}}) {
        std::string nm = name;
        F(n, name, [this, nm](Cpu*) { stub(nm + " (disc is read-only)", uint32_t(kErrNotSupported)); });
    }
}

void Portfolio::file_io(HleItem& ior, HleItem& f, uint32_t info) {
    // TDORT_LOG_FILE_IO=1: every file-device command (debugging).
    static const bool log_cmds = std::getenv("TDORT_LOG_FILE_IO") != nullptr;
    if (log_cmds)
        rt.log("file io: \"%s\" cmd %u offset %d send %u recv %u", f.guest_path.c_str(), unsigned(r8(info + ioinfo::Command)),
               int32_t(r32(info + ioinfo::Offset)), r32(info + ioinfo::SendLen), r32(info + ioinfo::RecvLen));
    if (f.writable) {
        const uint8_t cmd = r8(info + ioinfo::Command);
        const int32_t offset = int32_t(r32(info + ioinfo::Offset));
        const uint32_t sbuf = r32(info + ioinfo::SendBuf), slen = r32(info + ioinfo::SendLen);
        const uint32_t rbuf = r32(info + ioinfo::RecvBuf), rlen = r32(info + ioinfo::RecvLen);
        // Deleted while open (see delete_nvram_file): reads and writes fail.
        if (!f.fp && cmd != kCmdStatus) { complete_io(ior, kErrFsNoFile, 0); return; }
        auto resize = [&](uint64_t n) {
            std::error_code ec;
            if (f.fp) std::fflush(f.fp);
            fs::resize_file(fs::u8path(f.host_path), n, ec);
            f.file_size = n;
        };
        switch (cmd) {
        case kCmdWrite: {
            if (!guest_range_ok(sbuf, slen) || offset < 0) { complete_io(ior, kErrBadPtr, 0); return; }
            std::fseek(f.fp, offset, SEEK_SET);
            std::fwrite(&rt.mem.ram[sbuf], 1, slen, f.fp);
            std::fflush(f.fp);
            if (uint64_t(offset) + slen > f.file_size) f.file_size = uint64_t(offset) + slen;
            complete_io(ior, 0, slen);
            return;
        }
        case kCmdRead: {
            if (!guest_range_ok(rbuf, rlen) || offset < 0) { complete_io(ior, kErrBadPtr, 0); return; }
            if (uint64_t(offset) > f.file_size) { complete_io(ior, kErrEof, 0); return; }
            uint32_t n = uint32_t(std::min<uint64_t>(rlen, f.file_size - uint64_t(offset)));
            std::vector<uint8_t> buf(n);
            std::fseek(f.fp, offset, SEEK_SET);
            size_t got = n ? std::fread(buf.data(), 1, n, f.fp) : 0;
            rt.mem.write_block(rbuf, buf.data(), uint32_t(got));
            complete_io(ior, 0, uint32_t(got));
            return;
        }
        case kCmdStatus: {
            uint8_t st[filestatus::Size] = {};
            store_be32(st + devstatus::MaxStatusSize, filestatus::Size);
            store_be32(st + devstatus::BlockSize, 1);
            store_be32(st + devstatus::BlockCount, uint32_t(f.file_size));
            store_be32(st + filestatus::ByteCount, uint32_t(f.file_size));
            uint32_t n = std::min<uint32_t>(rlen, filestatus::Size);
            if (guest_range_ok(rbuf, n)) rt.mem.write_block(rbuf, st, n);
            complete_io(ior, 0, n);
            return;
        }
        case 6: /* FILECMD_ALLOCBLOCKS: grow (or shrink) by ioi_Offset blocks */
            resize(uint64_t(std::max<int64_t>(0, int64_t(f.file_size) + offset)));
            complete_io(ior, 0, 0);
            return;
        case 7: /* FILECMD_SETEOF: logical size in bytes */
            resize(uint64_t(std::max(0, offset)));
            complete_io(ior, 0, 0);
            return;
        case 10: /* FILECMD_SETTYPE: a 4-character type code; not kept */
            complete_io(ior, 0, 0);
            return;
        default: break;   // others handled below like disc files
        }
    }
    const uint8_t cmd = r8(info + ioinfo::Command);
    const uint32_t offset = r32(info + ioinfo::Offset);
    const uint32_t rbuf = r32(info + ioinfo::RecvBuf), rlen = r32(info + ioinfo::RecvLen);
    const uint32_t blocks = uint32_t((f.file_size + kBlock - 1) / kBlock);

    switch (cmd) {
    case kCmdRead: {
        if (f.is_dir) {
            // A directory's blocks: the extracted disc has no raw directory
            // data, so this reads as zeros. Escape from Monster Manor reads a
            // block of "$progdir" now and then ("El Kabong", to keep the drive
            // busy) and throws it away; a failure there stops the game.
            const uint32_t rbuf = r32(info + ioinfo::RecvBuf), rlen = r32(info + ioinfo::RecvLen);
            if (rlen && guest_range_ok(rbuf, rlen)) { std::vector<uint8_t> z(rlen, 0); rt.mem.write_block(rbuf, z.data(), rlen); }
            complete_io(ior, 0, rlen);
            return;
        }
        if (!f.fp) { complete_io(ior, kErrBadCommand, 0); return; }
        if (!guest_range_ok(rbuf, rlen)) { complete_io(ior, kErrBadPtr, 0); return; }
        if (rbuf < 0x1000 && std::getenv("TDORT_NULLREAD")) {
            std::string chain;
            uint32_t fp = c.r[11];
            for (int k = 0; k < 8 && fp > 16 && fp + 4 <= kRamEnd; ++k) {
                char b[24]; std::snprintf(b, sizeof b, " %08X", r32(fp - 4)); chain += b;
                fp = r32(fp - 12);
            }
            rt.log("read into %08X: lr %08X, frame chain%s; r4-r10 %08X %08X %08X %08X %08X %08X %08X", rbuf, c.r[14], chain.c_str(),
                   c.r[4], c.r[5], c.r[6], c.r[7], c.r[8], c.r[9], c.r[10]);
        }
        // As the disc driver does: a read must be whole blocks (BADPTR
        // otherwise), and nothing checks it against the file's length: a read
        // that starts past the end gets whatever follows on the disc, as one
        // that runs past it does (below). Here a read starting past the end
        // used to fail. TDORT_OLD_FILE_RULES=1: as before.
        if (!old_file_rules() && rlen % kBlock) { complete_io(ior, kErrFsBadPtr, 0); return; }
        const uint64_t start = uint64_t(offset) * kBlock;
        if (start > f.file_size && old_file_rules()) { complete_io(ior, kErrEof, 0); return; }
        // The OS reads whole blocks straight off the disc and does not stop at the
        // end of the file: a read past it transfers the full length (on a real
        // disc, whatever follows the file). Movie players rely on getting the full
        // length back (Creature Shock waits forever on a short last read). Past
        // EOF here reads as zero.
        uint64_t avail_blocks_bytes = start < uint64_t(blocks) * kBlock ? uint64_t(blocks) * kBlock - start : 0;
        uint32_t len = uint32_t(std::min<uint64_t>(rlen, avail_blocks_bytes));
        std::vector<uint8_t> buf(rlen, 0);
#if defined(_WIN32)
        _fseeki64(f.fp, int64_t(start), SEEK_SET);
#else
        fseeko(f.fp, off_t(start), SEEK_SET);
#endif
        size_t got = len ? std::fread(buf.data(), 1, len, f.fp) : 0;
        (void)got;
        // Past the file's last block a real disc gives the next file's blocks,
        // and 3DO data files are chunk files ("FILL" 0000BF0C ...). Stream
        // parsers walk a whole buffer by chunk sizes: Cowboy Casino's animation
        // streamer read zeros there as a chunk of size 0 and looped forever.
        // For a chunk file the rest of the read shows as one FILL chunk, which
        // streamers skip. TDORT_OLD_EOF_ZERO=1: plain zeros.
        static const bool old_eof = std::getenv("TDORT_OLD_EOF_ZERO") != nullptr;
        if (!old_eof && len < rlen && rlen - len >= 16 && looks_chunked(f)) {
            const uint32_t fill = rlen - len;
            std::memcpy(&buf[len], "FILL", 4);
            store_be32(&buf[len + 4], fill);
        }
        rt.mem.write_block(rbuf, buf.data(), rlen);   // invalidates any recompiled code it overwrites
        recent_reads_.push_back({f.guest_path, offset, rlen, rbuf, frame_no_});
        if (std::getenv("TDORT_LOG_READS"))
            rt.log("read %s block %u, %u bytes -> %08X (task %s, frame %u, options %08X flags %02X)", f.guest_path.c_str(), offset, rlen, rbuf, cur().name.c_str(), frame_no_, r32(info + ioinfo::CmdOptions), unsigned(r8(info + ioinfo::Flags)));
        if (recent_reads_.size() > 8) recent_reads_.pop_front();
        if (rt.cfg.trace || std::getenv("TDORT_TRACE_READS"))
            rt.log("read %s block %u: %u bytes (%u from the file) -> %08X-%08X", f.guest_path.c_str(), offset, rlen, len, rbuf, rbuf + rlen);
        // A CD drive moves about 300 KB a second (5 KB a frame), one request
        // at a time. An asynchronous read finishes when the drive would be
        // done with it. Streaming code depends on that pace: Twisted's stream
        // reaches a "wait" chunk only after the subscribers have answered
        // its start command; with reads finishing at once it got there first,
        // cleared the pending answers and the opening was abandoned.
        // TDORT_CD_SPEED=<bytes per frame> (0: instant, the old behaviour).
        static const uint32_t cd_bpf = [] {
            const char* e = std::getenv("TDORT_CD_SPEED");
            return e ? uint32_t(std::strtoul(e, nullptr, 10)) : 5120u;
        }();
        // The drive's time is counted in bytes (cd_bpf a frame), so several
        // small reads can finish in the same frame, as they would on the drive.
        // A synchronous read (DoIO) makes its task wait for the drive too
        // (TDORT_CD_SYNC=0: synchronous reads are instant, as before).
        static const bool sync_wait = [] { const char* e = std::getenv("TDORT_CD_SYNC"); return !(e && e[0] == '0'); }();
        const bool timed = cd_bpf && !old_io() && (!io_quick_ || (sync_wait && disc_can_wait()));
        if (timed) {
            const uint64_t now = uint64_t(frame_no_) * cd_bpf;
            // A synchronous read may start where the drive finished (see cd_req_bytes).
            const uint64_t begin = std::max(cd_free_pos_, cd_resume_from(now, cd_bpf));
            // A read that carries on where the last one of the same file ended
            // pays no request cost: the drive goes straight on (streamed films,
            // Gex's and Casper's, are timed against their sound; Quarantine
            // reads its files a block at a time). A new file or a jump pays it.
            const bool carries_on = f.num == cd_last_file_ && offset == cd_last_block_;
            cd_last_file_ = f.num; cd_last_block_ = offset + rlen / kBlock;
            cd_free_pos_ = begin + rlen + (carries_on ? 0 : cd_req_bytes());
            const uint32_t due = std::max<uint32_t>(frame_no_ + 1, uint32_t((cd_free_pos_ + cd_bpf - 1) / cd_bpf));
            if (io_doio_ || !io_quick_) { cd_waiter_ = cur().item; cd_wait_due_ = due; }
            // SendIO with IO_QUICK asks for completion at once if the device
            // can; a read the drive can't finish this frame goes on in the
            // background, as the kernel does (only DoIO waits). Gex's film
            // player sends its 116 KB reads that way; made to sleep for each,
            // it fell 23 frames behind its own sound and gave the film up.
            // TDORT_OLD_QUICK_SENDIO=1: the sender sleeps until the read ends.
            static const bool old_qs = std::getenv("TDORT_OLD_QUICK_SENDIO") != nullptr;
            if (io_quick_ && !io_doio_ && !old_qs && cd_free_pos_ > now + cd_bpf) io_quick_ = false;
            if (!io_quick_) {
                w32(ior.addr + ioreq::Flags, r32(ior.addr + ioreq::Flags) & ~kIoDone);
                vbl_io_.push_back({ior.num, cur().item, 0, rlen, due, begin, cd_free_pos_});
                return;
            }
            complete_io(ior, 0, rlen);
            // Short reads the drive finishes within this frame cost no wait.
            if (cd_free_pos_ > now + cd_bpf) {
                static bool said = false;
                if (!said) { said = true; rt.log("CD: a synchronous read (%u bytes of %s) waits for the drive until frame %u (TDORT_CD_SYNC=0: no wait)", rlen, f.guest_path.c_str(), due); }
                sleep_until(due);
            }
            return;
        }
        complete_io(ior, 0, rlen);
        return;
    }
    case kCmdStatus: {
        uint8_t st[filestatus::Size] = {};
        auto put = [&](uint32_t off, uint32_t v) { store_be32(st + off, v); };
        put(devstatus::MaxStatusSize, filestatus::Size);
        put(devstatus::BlockSize, kBlock);
        put(devstatus::BlockCount, blocks);
        put(filestatus::ByteCount, uint32_t(f.file_size));
        // The rest as the file driver fills it: driver DI_FILE, family
        // DS_DEVTYPE_FILE, the file's flags and, the disc being read-only,
        // DS_USAGE_READONLY (all were 0). TDORT_OLD_FILE_RULES=1: as before.
        if (!old_file_rules()) {
            st[0] = 0x05;                                        // ds_DriverIdentity: DI_FILE
            st[2] = 3;                                           // ds_FamilyCode: DS_DEVTYPE_FILE
            put(devstatus::FlagWord, f.is_dir ? 0x07 : 0x02);    // as its directory entry
            put(devstatus::UsageFlags, 0x20000000);              // DS_USAGE_READONLY
        }
        uint32_t n = std::min<uint32_t>(rlen, filestatus::Size);
        if (!guest_range_ok(rbuf, n)) { complete_io(ior, kErrBadPtr, 0); return; }
        rt.mem.write_block(rbuf, st, n);
        complete_io(ior, 0, n);
        return;
    }
    case kFileCmdReadDir: {
        // ioi_Offset selects the entry, counting from 1.
        if (!f.is_dir) { complete_io(ior, kErrBadCommand, 0); return; }
        std::vector<fs::directory_entry> ents;
        std::error_code ec;
        for (auto& de : fs::directory_iterator(fs::u8path(f.host_path), ec)) ents.push_back(de);
        std::sort(ents.begin(), ents.end(), [](auto& a, auto& b) { return a.path().filename() < b.path().filename(); });
        if (offset == 0 || offset > ents.size()) { complete_io(ior, old_error_codes() ? kErrEof : kErrFsNoFile, 0); return; }
        uint8_t e[direntry::Size];
        fill_dir_entry(ents[offset - 1].path().u8string(), offset, e);
        uint32_t n = std::min<uint32_t>(rlen, direntry::Size);
        if (!guest_range_ok(rbuf, n)) { complete_io(ior, kErrBadPtr, 0); return; }
        rt.mem.write_block(rbuf, e, n);
        complete_io(ior, 0, n);
        return;
    }
    case kFileCmdGetPath: {
        std::string p = "/cd-rom" + (f.guest_path == "/" ? std::string() : f.guest_path);
        uint32_t n = std::min<uint32_t>(rlen ? rlen - 1 : 0, uint32_t(p.size()));
        if (rlen && guest_range_ok(rbuf, n + 1)) { rt.mem.write_block(rbuf, p.data(), n); w8(rbuf + n, 0); }
        complete_io(ior, 0, n);
        return;
    }
    case 12: {   // FILECMD_FSSTAT: the file system's size and free space
        // Creature Shock checks the free save memory before it makes its
        // settings file; with no answer it made none and kept every volume
        // at 0, so the game was silent. NVRAM is 32 KB, its free space what
        // the saved files leave; the disc has no free space.
        // FileSystemStat { BitMap, CreateTime, BlockSize, Size, MaxFileSize, Free, Used }.
        static const bool old_fsstat = std::getenv("TDORT_OLD_FSSTAT") != nullptr;
        if (old_fsstat) { stub("file cmd 12"); complete_io(ior, kErrBadCommand, 0); return; }
        std::string nv;
        const bool nvram = f.guest_path.size() >= 6 && ieq(f.guest_path.substr(0, 6), "/nvram");
        uint32_t bsize = kBlock, size = blocks, used = blocks, free_ = 0;
        if (nvram) {
            constexpr uint32_t kNvram = 32768, kPerFile = 64;   // a file's header in the save memory
            uint64_t total = 0;
            std::error_code ec;
            if (nvram_path("/NVRAM/x", nv))
                for (auto& de : fs::directory_iterator(fs::u8path(nv).parent_path(), ec))
                    if (de.is_regular_file(ec)) total += de.file_size(ec) + kPerFile;
            bsize = 1; size = kNvram;
            used = uint32_t(std::min<uint64_t>(total, kNvram));
            free_ = kNvram - used;
        } else {
            // The disc: its whole size (counted once from the extracted files), all in use.
            static const uint32_t disc = [this] {
                uint64_t b = 0; std::error_code ec;
                for (auto it = fs::recursive_directory_iterator(fs::u8path(disc_root()), ec);
                     !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
                    if (it->is_regular_file(ec)) b += (it->file_size(ec) + kBlock - 1) / kBlock;
                return uint32_t(b);
            }();
            size = used = disc;
        }
        uint8_t st[28] = {};
        // The disc driver has no file system figures and fills the structure
        // with zeros; only the save memory reports its size and free space.
        // TDORT_OLD_FILE_RULES=1: the disc's size, as before.
        if (!nvram && !old_file_rules()) {
            const uint32_t n0 = std::min<uint32_t>(rlen, sizeof st);
            if (n0 && !guest_range_ok(rbuf, n0)) { complete_io(ior, kErrBadPtr, 0); return; }
            if (n0) rt.mem.write_block(rbuf, st, n0);
            complete_io(ior, 0, n0);
            return;
        }
        store_be32(st + 0, 0x3E);                 // all fields but the creation time
        store_be32(st + 8, bsize);
        store_be32(st + 12, size);
        store_be32(st + 16, free_);
        store_be32(st + 20, free_);
        store_be32(st + 24, used);
        const uint32_t n = std::min<uint32_t>(rlen, sizeof st);
        if (n && !guest_range_ok(rbuf, n)) { complete_io(ior, kErrBadPtr, 0); return; }
        if (n) rt.mem.write_block(rbuf, st, n);
        complete_io(ior, 0, n);
        return;
    }
    case kCmdWrite:
        stub("file write (disc is read-only)");
        complete_io(ior, kErrNotSupported, 0);
        return;
    default:
        stub("file cmd " + std::to_string(cmd));
        complete_io(ior, kErrBadCommand, 0);
    }
}


// A read cancelled with AbortIO gives back the drive time it hasn't used, and
// the reads queued after it move up, as on the console, where it is only taken
// off the driver's list. Kept, it added up: the Woody Woodpecker player sends
// and cancels reads all through a cartoon (112,000 in 10 minutes), the drive
// ended up hours behind, and the first real read after that froze the film.
// TDORT_OLD_ABORT_TIME=1: a cancelled read still takes its time.
void Portfolio::cd_read_aborted(uint64_t from, uint64_t to) {
    static const bool old = std::getenv("TDORT_OLD_ABORT_TIME") != nullptr;
    static const uint32_t cd_bpf = [] { const char* e = std::getenv("TDORT_CD_SPEED"); return e ? uint32_t(std::strtoul(e, nullptr, 10)) : 5120u; }();
    const uint64_t now = uint64_t(frame_no_) * cd_bpf;
    if (old || !cd_bpf || to <= std::max(from, now)) return;
    const uint64_t freed = to - std::max(from, now);
    for (VblIo& v : vbl_io_)
        if (v.cd_to && v.cd_from >= to) {
            v.cd_from -= freed; v.cd_to -= freed;
            v.due_frame = std::max<uint32_t>(frame_no_ + 1, uint32_t((v.cd_to + cd_bpf - 1) / cd_bpf));
        }
    if (cd_open_from_ >= to) cd_open_from_ -= freed;
    if (cd_free_pos_ >= to) cd_free_pos_ -= freed;
}

// Finding a file costs the drive time before its data comes: the file
// system reads directory blocks, the head moves to the file, and the last
// sector of every read comes whole. Measured in the Opera reference while
// Escape from Monster Manor loads its first level (36 files, 1.3 MB): the
// drive read 670 sectors and started 170 separate requests, which took 324
// frames where the data alone takes 252. Charging 1.5 frames (7.5 KB of
// drive time) a file brings the level's ready point to within 3 frames of
// the console's; without it the level was ready a second early, so the
// comparison's first walk started before the console's.
// TDORT_CD_OPEN_BYTES=<bytes of drive time a file>; TDORT_OLD_OPEN_WAIT=1: free, as before.
// A disc read takes the drive's time even when the game has only one task:
// that task sleeps until the data is in, as on the console. Slayer reads its
// 1 MB opening animation before its other tasks exist; that read was instant,
// and its logo came up 3.5 s before the console's. TDORT_OLD_SOLO_LOAD=1: a
// lone task's disc reads are instant, as before.
// Where the current task's next disc request may start: where the drive
// finished, if this is the frame the task was due back from waiting for it
// (it would have asked at once), else now.
uint64_t Portfolio::cd_resume_from(uint64_t now, uint32_t cd_bpf) {
    if (old_req_cost() || cd_waiter_ != cur().item || cd_wait_due_ != frame_no_ || now < cd_bpf) return now;
    cd_wait_due_ = ~0u;                                        // only the first request
    return std::max<uint64_t>(cd_free_pos_, now - cd_bpf);
}

bool Portfolio::disc_can_wait() const {
    static const bool old_solo = std::getenv("TDORT_OLD_SOLO_LOAD") != nullptr;
    return multitasking() || !old_solo;
}

uint32_t Portfolio::cd_busy_bytes() const {
    static const uint32_t cd_bpf = [] { const char* e = std::getenv("TDORT_CD_SPEED"); return e ? uint32_t(std::strtoul(e, nullptr, 10)) : 5120u; }();
    const uint64_t now = uint64_t(frame_no_) * cd_bpf;
    return cd_free_pos_ > now ? uint32_t(std::min<uint64_t>(cd_free_pos_ - now, cd_bpf)) : 0u;
}

void Portfolio::cd_open_cost() {
    static const uint64_t open_bytes = [] { const char* e = std::getenv("TDORT_CD_OPEN_BYTES"); return e ? uint64_t(std::strtoull(e, nullptr, 10)) : old_req_cost() ? 7680ull : 2048ull + cd_req_bytes(); }();
    static const uint32_t cd_bpf = [] { const char* e = std::getenv("TDORT_CD_SPEED"); return e ? uint32_t(std::strtoul(e, nullptr, 10)) : 5120u; }();
    static const bool old_open = std::getenv("TDORT_OLD_OPEN_WAIT") != nullptr;
    if (old_open || !open_bytes || !cd_bpf || old_io() || !disc_can_wait()) return;
    const uint64_t now = uint64_t(frame_no_) * cd_bpf;
    cd_open_from_ = std::max<uint64_t>(cd_free_pos_, cd_resume_from(now, cd_bpf));
    cd_free_pos_ = cd_open_from_ + open_bytes;
    cd_waiter_ = cur().item; cd_wait_due_ = uint32_t((cd_free_pos_ + cd_bpf - 1) / cd_bpf);
}

// Opening a file is a disc operation: the file system reads its directory
// blocks, and the drive serves requests in order, so an open made while the
// drive is busy waits behind the reads already queued. Casper opens its intro
// film a second time while eight 128 KB stream reads are queued; in the Opera
// reference that open's directory read comes after them and the film starts
// 4.4 s after the screen goes black. Returning at once, the film started after
// 1.2 s and the comparison fell 3 s behind. Called after the result is set.
// TDORT_OLD_OPEN_BLOCK=1: opens return at once, as before.
// The open waits for the reads queued before it, not for its own drive time:
// that time is already queued ahead of the file's first read. Waiting for it
// too rounded each open up to a whole frame and then the first read up to
// another. Quarantine loads a level from 73 small files; each file took 3 to
// 4 frames where the console takes 1.5, and the load ran 2.5 s long (644
// frames, the console's 488). TDORT_OLD_OPEN_SELF=1: the open also waits for
// its own drive time, as before.
void Portfolio::cd_wait_drive() {
    static const uint32_t cd_bpf = [] { const char* e = std::getenv("TDORT_CD_SPEED"); return e ? uint32_t(std::strtoul(e, nullptr, 10)) : 5120u; }();
    static const bool old_block = std::getenv("TDORT_OLD_OPEN_BLOCK") != nullptr;
    static const bool old_open = std::getenv("TDORT_OLD_OPEN_WAIT") != nullptr;
    if (old_block || old_open || !cd_bpf || old_io() || !disc_can_wait()) return;
    const uint64_t now = uint64_t(frame_no_) * cd_bpf;
    static const bool old_self = std::getenv("TDORT_OLD_OPEN_SELF") != nullptr;
    const uint64_t until = old_self ? cd_free_pos_ : cd_open_from_;
    if (until <= now + cd_bpf) return;
    sleep_until(uint32_t((until + cd_bpf - 1) / cd_bpf));
}

void Portfolio::cd_load_wait(uint32_t bytes, const std::string& what) {
    if (const uint32_t due = cd_load_due(bytes, what)) sleep_until(due);
}

// The frame a load of this many bytes ends on the drive, or 0 when it ends
// within this frame (or loads are not timed).
uint32_t Portfolio::cd_load_due(uint32_t bytes, const std::string& what) {
    static const uint32_t cd_bpf = [] {
        const char* e = std::getenv("TDORT_CD_SPEED");
        return e ? uint32_t(std::strtoul(e, nullptr, 10)) : 5120u;
    }();
    static const bool on = [] {
        const char* e = std::getenv("TDORT_CD_SYNC"); if (e && e[0] == '0') return false;
        return std::getenv("TDORT_OLD_LOADWAIT") == nullptr;
    }();
    if (!on || !cd_bpf || old_io() || !disc_can_wait()) return 0;
    // A whole-file load or a disk stream read of a block or more is several
    // requests (the file's status, then its reads), each with its cost (see
    // cd_req_bytes): 3584 bytes a load (TDORT_CD_LOAD_BYTES). Escape from
    // Monster Manor loads its levels this way (318 frames; the console's 321)
    // and AI Shougi its board (396; 385).
    static const uint64_t load_bytes = [] { const char* e = std::getenv("TDORT_CD_LOAD_BYTES"); return e ? uint64_t(std::strtoull(e, nullptr, 10)) : 3584ull; }();
    const uint64_t now = uint64_t(frame_no_) * cd_bpf;
    // Reads of less than a block (a disk stream's small reads, Fun 'n Games'
    // music sequencer: 4 to 76 bytes a call) come from the stream's buffer and
    // make no request; charged 2560 bytes each, its music task never caught
    // up and the game never started.
    cd_free_pos_ = std::max(cd_free_pos_, now) + bytes + (old_req_cost() || bytes < kBlock ? 0 : load_bytes);
    if (cd_free_pos_ <= now + cd_bpf) return 0;             // finished within this frame
    const uint32_t due = uint32_t((cd_free_pos_ + cd_bpf - 1) / cd_bpf);
    static bool said = false;
    if (!said) { said = true; rt.log("CD: loading %s (%u bytes) waits for the drive until frame %u (TDORT_OLD_LOADWAIT=1: no wait)", what.c_str(), bytes, due); }
    return due;
}

} // namespace tdort
