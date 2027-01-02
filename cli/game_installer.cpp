// game_installer.cpp - packs one converted game into a Windows Setup program.
//
// A converted game is its .exe and its data folder(s), so a Setup for it is an
// Inno Setup script naming those files. The script is written here, with an
// icon and a small picture made from the game's cover, and compiled by Inno
// Setup's ISCC.exe, the free tool that also makes 3DO to PC's own installer.
//
// Only what the game needs goes in: the .exe, data\ (and data_disc2\, ...),
// the cover, its settings, and an HD texture pack without the pictures
// collected to make it. Left out: build files, logs, screenshots, and the
// disc's path in game.cfg (a folder on this PC). Saves go in only when asked.
//
// The game writes its saves beside its .exe, so Setup installs for the current
// user (%LOCALAPPDATA%\Programs\<title>), where that is allowed without
// administrator rights.
//
// It is here and not in core\, whose sources are the fingerprint that tells
// the launcher a game was built by another version: making installers changes
// nothing in the games.
#include "game_installer.h"
#include "../core/src/cover.h"
#include "tdo/toolchain.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <vector>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace fs = std::filesystem;

namespace {

std::string lower(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c = char(c + 32);
    return s;
}

// "Lost_Files_of_Sherlock_Holmes_The" -> "The Lost Files of Sherlock Holmes"
std::string title_from_folder(std::string s) {
    for (char& c : s) if (c == '_') c = ' ';
    while (!s.empty() && s.back() == ' ') s.pop_back();
    if (s.size() > 4 && s.compare(s.size() - 4, 4, " The") == 0) {
        s.resize(s.size() - 4);
        while (!s.empty() && (s.back() == ',' || s.back() == ' ')) s.pop_back();
        s = "The " + s;
    }
    return s;
}

// A title as a file or folder name.
std::string file_name_of(const std::string& title) {
    std::string r;
    for (char c : title) {
        if (c == ':' ) { r += " -"; continue; }
        if ((unsigned char)c < 32 || std::string("<>\"/\\|?*{}").find(c) != std::string::npos) continue;
        r += c;
    }
    while (!r.empty() && (r.back() == ' ' || r.back() == '.')) r.pop_back();
    while (!r.empty() && r.front() == ' ') r.erase(0, 1);
    return r;
}

// Text as a [Setup] value or a constant-expanded parameter: "{" starts a constant.
std::string esc(const std::string& s) {
    std::string r;
    for (char c : s) { if (c == '{') r += "{{"; else if ((unsigned char)c >= 32) r += c; }
    return r;
}
// Text inside a "quoted" parameter.
std::string q(const std::string& s) {
    std::string r = "\"";
    for (char c : s) { if (c == '"') r += '"'; r += c; }
    return r + "\"";
}

std::string win(const fs::path& p) {
    std::string s = p.u8string();
    std::replace(s.begin(), s.end(), '/', '\\');
    return s;
}

void put16(std::vector<uint8_t>& v, size_t at, uint32_t x) { v[at] = uint8_t(x); v[at + 1] = uint8_t(x >> 8); }
void put32(std::vector<uint8_t>& v, size_t at, uint32_t x) { put16(v, at, x); put16(v, at + 2, x >> 16); }

bool write_file(const fs::path& p, const void* data, size_t n) {
    std::ofstream f(p, std::ios::binary);
    return f && f.write(static_cast<const char*>(data), std::streamsize(n)) && f.flush();
}

// The cover fitted into a white square, as the 24-bit .bmp Setup's pages show.
bool write_wizard_bmp(const tdo::Image& s, const fs::path& file) {
    constexpr int N = 138;
    const double k = std::min(double(N) / s.w, double(N) / s.h);
    const int w = std::max(1, int(s.w * k)), h = std::max(1, int(s.h * k)), ox = (N - w) / 2, oy = (N - h) / 2;
    const size_t stride = (size_t(N) * 3 + 3) & ~size_t(3);
    std::vector<uint8_t> b(54 + stride * N, 255);
    std::fill(b.begin(), b.begin() + 54, uint8_t(0));
    b[0] = 'B'; b[1] = 'M';
    put32(b, 2, uint32_t(b.size())); put32(b, 10, 54); put32(b, 14, 40);
    put32(b, 18, N); put32(b, 22, N); put16(b, 26, 1); put16(b, 28, 24); put32(b, 34, uint32_t(stride * N));
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            // the average of the cover's pixels under this one
            const int x0 = int(int64_t(x) * s.w / w), x1 = std::max(x0 + 1, int(int64_t(x + 1) * s.w / w));
            const int y0 = int(int64_t(y) * s.h / h), y1 = std::max(y0 + 1, int(int64_t(y + 1) * s.h / h));
            double c[3] = {0, 0, 0}; int n = 0;
            for (int yy = y0; yy < y1 && yy < s.h; ++yy)
                for (int xx = x0; xx < x1 && xx < s.w; ++xx, ++n) {
                    const uint8_t* p = &s.rgba[(size_t(yy) * s.w + xx) * 4];
                    const double a = p[3] / 255.0;
                    for (int i = 0; i < 3; ++i) c[i] += p[i] * a + 255 * (1 - a);
                }
            if (!n) continue;
            uint8_t* d = &b[54 + size_t(N - 1 - (oy + y)) * stride + size_t(ox + x) * 3];
            for (int i = 0; i < 3; ++i) d[i] = uint8_t(std::min(255.0, c[2 - i] / n + 0.5));
        }
    return write_file(file, b.data(), b.size());
}

fs::path env_path(const char* name) {
#if defined(_WIN32)
    wchar_t buf[2048];
    const DWORD n = GetEnvironmentVariableW(fs::u8path(name).wstring().c_str(), buf, 2048);
    return n && n < 2048 ? fs::path(buf) : fs::path();
#else
    const char* v = std::getenv(name);
    return v ? fs::u8path(v) : fs::path();
#endif
}

// Inno Setup's command-line compiler: TDO_ISCC, next to the app
// (toolchain\inno), or where Inno Setup installs itself.
fs::path find_iscc() {
    std::error_code ec;
    std::vector<fs::path> c{env_path("TDO_ISCC"), fs::u8path(tdo::module_dir()) / "toolchain" / "inno" / "ISCC.exe"};
    for (const char* dir : {"Inno Setup 7", "Inno Setup 6"}) {
        for (const char* v : {"ProgramFiles(x86)", "ProgramFiles"})
            if (const fs::path p = env_path(v); !p.empty()) c.push_back(p / dir / "ISCC.exe");
        if (const fs::path p = env_path("LOCALAPPDATA"); !p.empty()) c.push_back(p / "Programs" / dir / "ISCC.exe");
    }
    for (const fs::path& p : c) if (!p.empty() && fs::is_regular_file(p, ec)) return p;
    return {};
}

int run(const fs::path& exe, const fs::path& script) {
#if defined(_WIN32)
    // Started directly, not through cmd: any character may be in the paths.
    std::wstring cmd = L"\"" + exe.wstring() + L"\" /Q \"" + script.wstring() + L"\"";
    STARTUPINFOW si{}; si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.wstring().c_str(), cmd.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi)) return -1;
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD rc = 1;
    GetExitCodeProcess(pi.hProcess, &rc);
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    return int(rc);
#else
    (void)exe; (void)script;
    return -1;
#endif
}

struct TempDir {
    fs::path dir;
    ~TempDir() { std::error_code ec; if (!dir.empty()) fs::remove_all(dir, ec); }
};

int make(const GameInstallerOptions& o) {
    std::error_code ec;
    const fs::path game = fs::weakly_canonical(fs::absolute(o.game, ec), ec);
    fs::path folder = game.filename();
    if (folder.empty()) folder = game.parent_path().filename();   // "...\Doom\"
    // The game's .exe, as the launcher finds it: named after the folder, else the first.
    fs::path exe;
    std::vector<fs::path> exes;
    for (const auto& e : fs::directory_iterator(game, ec))
        if (e.is_regular_file(ec) && lower(e.path().extension().u8string()) == ".exe" &&
            lower(e.path().filename().u8string()).rfind("unins", 0) != 0) exes.push_back(e.path());
    std::sort(exes.begin(), exes.end());
    for (const fs::path& e : exes) if (lower(e.stem().u8string()) == lower(folder.u8string())) exe = e;
    if (exe.empty() && !exes.empty()) exe = exes[0];
    if (exe.empty() || !fs::is_directory(game / "data", ec)) {
        std::fprintf(stderr, "error: %s is not a converted game (it needs the game's .exe and its data folder)\n", win(game).c_str());
        return 1;
    }
    const std::string title = o.title.empty() ? title_from_folder(folder.u8string()) : o.title;
    const std::string name = file_name_of(title);
    if (name.empty()) { std::fprintf(stderr, "error: the game needs a name (--title)\n"); return 1; }

    const fs::path iscc = find_iscc();
    if (iscc.empty()) {
        std::fprintf(stderr, "error: Inno Setup 6 was not found. It is free and makes the installer: https://jrsoftware.org/isdl.php\n");
        return 2;
    }
    const fs::path out_dir = o.out_dir.empty() ? game.parent_path().parent_path() / "installers" : fs::absolute(o.out_dir, ec);
    fs::create_directories(out_dir, ec);

    TempDir tmp;
    tmp.dir = fs::temp_directory_path(ec) /
              ("3do-installer-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    if (!fs::create_directories(tmp.dir, ec)) { std::fprintf(stderr, "error: cannot write to the temporary folder\n"); return 3; }

    uint64_t total = 0;
    std::string files;
    auto add_file = [&](const fs::path& src, const char* dest = "{app}") {
        if (!fs::is_regular_file(src, ec)) return;
        total += fs::file_size(src, ec);
        files += "Source: " + q(win(src)) + "; DestDir: " + q(dest) + "; Flags: ignoreversion\n";
    };
    auto add_dir = [&](const fs::path& src, const std::string& excludes = "") {
        if (!fs::is_directory(src, ec)) return;
        uint64_t n = 0;
        for (const auto& e : fs::recursive_directory_iterator(src, fs::directory_options::skip_permission_denied, ec))
            if (e.is_regular_file(ec)) { total += e.file_size(ec); ++n; }
        if (!n) return;
        files += "Source: " + q(win(src) + "\\*") + "; DestDir: " + q("{app}\\" + src.filename().u8string()) +
                 (excludes.empty() ? "" : "; Excludes: " + q(excludes)) +
                 "; Flags: ignoreversion recursesubdirs createallsubdirs skipifsourcedoesntexist\n";
    };
    add_file(exe);
    add_dir(game / "data");
    for (int k = 2; k < 16; ++k) add_dir(game / ("data_disc" + std::to_string(k)));
    fs::path cover;
    for (const char* n : {"cover", "boxart", "box", "folder", "front"})   // the launcher's names
        for (const char* x : {".png", ".jpg", ".jpeg", ".bmp"})
            if (cover.empty() && fs::is_regular_file(game / (std::string(n) + x), ec)) cover = game / (std::string(n) + x);
    if (!cover.empty()) add_file(cover);
    for (const char* n : {"patches.cfg", "controls.cfg", "fps60.cfg"}) add_file(game / n);
    add_dir(game / "textures", "\\dump,\\video\\dump,\\video\\screen\\dump,*.log");
    if (o.saves) { add_dir(game / "nvram"); add_dir(game / "savestates"); }

    // game.cfg without the disc's path on this PC
    if (std::ifstream in(game / "game.cfg"); in) {
        std::string line, text;
        while (std::getline(in, line))
            if (line.rfind("disc=", 0) != 0 && line.rfind("# disc:", 0) != 0) text += line + "\n";
        in.close();
        write_file(tmp.dir / "game.cfg", text.data(), text.size());
        add_file(tmp.dir / "game.cfg");
    }

    std::string pictures;
    if (tdo::Image img; !cover.empty() && tdo::load_image(cover, img)) {
        const auto ico = tdo::make_ico(img);
        if (write_file(tmp.dir / "game.ico", ico.data(), ico.size())) pictures += "SetupIconFile=" + win(tmp.dir / "game.ico") + "\n";
        if (write_wizard_bmp(img, tmp.dir / "game.bmp")) pictures += "WizardSmallImageFile=" + win(tmp.dir / "game.bmp") + "\n";
    }

    const std::string exe_name = esc(exe.filename().u8string());
    const std::string setup_name = name + " Setup";
    std::string iss =
        "\xEF\xBB\xBF; Written by 3DO to PC for one game.\n"
        "[Setup]\n"
        "AppId=3DO to PC game - " + esc(name) + "\n"
        "AppName=" + esc(title) + "\n"
        "AppVerName=" + esc(title) + "\n"
        "AppVersion=1.0\n"
        "AppPublisher=Converted with 3DO to PC\n"
        "DefaultDirName={localappdata}\\Programs\\" + esc(name) + "\n"
        "DisableProgramGroupPage=yes\n"
        "PrivilegesRequired=lowest\n"       // the game saves beside its .exe, so never in Program Files
        "ArchitecturesAllowed=x64compatible\n"
        "MinVersion=10.0\n"
        "OutputDir=" + win(out_dir) + "\n"
        "OutputBaseFilename=" + setup_name + "\n" + pictures +
        "UninstallDisplayIcon={app}\\" + exe_name + "\n"
        "UninstallDisplayName=" + esc(title) + "\n"
        "WizardStyle=modern\n"
        // Most of a disc is film and sound that is packed already: the stronger
        // settings take much longer and save little.
        "Compression=lzma2/normal\n"
        "SolidCompression=no\n";
    // One Setup .exe can hold 4.2 GB; a larger game gets .bin files beside it.
    if (total > 4000000000ull) iss += "DiskSpanning=yes\nDiskSliceSize=max\n";
    iss +=
        "\n[Tasks]\n"
        "Name: \"desktopicon\"; Description: \"Create a desktop shortcut\"\n"
        "\n[Files]\n" + files +
        "\n[Icons]\n"
        "Name: " + q("{autoprograms}\\" + esc(name)) + "; Filename: " + q("{app}\\" + exe_name) + "; WorkingDir: \"{app}\"\n"
        "Name: " + q("{autodesktop}\\" + esc(name)) + "; Filename: " + q("{app}\\" + exe_name) + "; WorkingDir: \"{app}\"; Tasks: desktopicon\n"
        "\n[Run]\n"
        "Filename: " + q("{app}\\" + exe_name) + "; WorkingDir: \"{app}\"; Description: " + q("Play " + esc(title)) + "; Flags: postinstall skipifsilent nowait\n"
        "\n[UninstallDelete]\n";
    for (const char* n : {"tdort.log", "tdort_report.txt", "interp_hits.txt", "game.cfg", "patches.cfg", "controls.cfg", "fps60.cfg"})
        iss += std::string("Type: files; Name: \"{app}\\") + n + "\"\n";
    iss +=
        "Type: filesandordirs; Name: \"{app}\\textures\\dump\"\n"   // pictures collected, not the pack
        "Type: dirifempty; Name: \"{app}\\textures\"\n"
        "Type: dirifempty; Name: \"{app}\"\n"
        "\n[Code]\n"
        // Saves are the player's: kept unless they say otherwise (and always when uninstalled silently).
        "procedure CurUninstallStepChanged(Step: TUninstallStep);\n"
        "var A: String;\n"
        "begin\n"
        "  A := ExpandConstant('{app}');\n"
        "  if (Step = usPostUninstall) and (not UninstallSilent) and\n"
        "     (DirExists(A + '\\nvram') or DirExists(A + '\\savestates') or DirExists(A + '\\screenshots')) then\n"
        "    if MsgBox('Delete your saved games and screenshots too?', mbConfirmation, MB_YESNO or MB_DEFBUTTON2) = IDYES then\n"
        "    begin\n"
        "      DelTree(A + '\\nvram', True, True, True);\n"
        "      DelTree(A + '\\savestates', True, True, True);\n"
        "      DelTree(A + '\\screenshots', True, True, True);\n"
        "      RemoveDir(A);\n"
        "    end;\n"
        "end;\n";
    const fs::path script = tmp.dir / "game.iss";
    if (!write_file(script, iss.data(), iss.size())) { std::fprintf(stderr, "error: cannot write the installer's script\n"); return 3; }
    if (std::getenv("TDO_SHOW_ISS")) std::puts(iss.c_str());

    std::printf("Packing %s (%llu MB)...\n", title.c_str(), (unsigned long long)((total + 500000) / 1000000));
    std::fflush(stdout);
    const int rc = run(iscc, script);
    const fs::path setup = out_dir / fs::u8path(setup_name + ".exe");
    if (rc != 0 || !fs::is_regular_file(setup, ec)) {
        std::fprintf(stderr, "error: Inno Setup could not make the installer (code %d)\n", rc);
        return 3;
    }
    std::printf("Installer: %s\n", win(setup).c_str());
    return 0;
}

}  // namespace

int make_game_installer(const GameInstallerOptions& o) {
    try { return make(o); }
    catch (const std::exception& e) { std::fprintf(stderr, "error: %s\n", e.what()); return 3; }
}
