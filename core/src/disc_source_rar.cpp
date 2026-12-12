// disc_source_rar.cpp - RAR archives, through UnRAR's DLL interface (built
// in statically). Kept apart from disc_source.cpp because UnRAR's headers
// define many macros.
//
// UnRAR (third_party/unrar, unmodified) is used under its licence, which asks
// for this paragraph: UnRAR source code may be used in any software to handle
// RAR archives without limitations free of charge, but cannot be used to
// develop RAR (WinRAR) compatible archiver and to re-create RAR compression
// algorithm, which is proprietary. Distribution of modified UnRAR source code
// in separate form or as a part of other software is permitted, provided that
// full text of this paragraph, starting from "UnRAR source code" words, is
// included in license, or in documentation if license is not available, and in
// source code comments of resulting package.
#include <cctype>
#include <filesystem>
#include <string>
#ifdef _WIN32
#include <windows.h>      // what dll.hpp needs on Windows (HANDLE, PASCAL)
#else
#include "rar.hpp"        // elsewhere UnRAR's own headers define them
#endif
#include "dll.hpp"

namespace fs = std::filesystem;

namespace tdo {

// ---- RAR --------------------------------------------------------------------

// For "Game.part3.rar" of a multi-part archive, the first part (Game.part1.rar
// or Game.part01.rar): UnRAR unpacks a multi-part archive from its first part.
fs::path first_part(const fs::path& src) {
    const std::string stem = src.stem().u8string();          // "Game.part3"
    const auto dot = stem.rfind('.');
    if (dot == std::string::npos) return src;
    std::string tail = stem.substr(dot + 1);                 // "part3"
    for (auto& c : tail) c = char(std::tolower(static_cast<unsigned char>(c)));
    if (tail.size() < 5 || tail.compare(0, 4, "part") != 0) return src;
    const std::string digits = tail.substr(4);
    if (digits.find_first_not_of("0123456789") != std::string::npos) return src;
    std::string one(digits.size() - 1, '0'); one += '1';
    fs::path p = src.parent_path() / fs::u8path(stem.substr(0, dot + 5) + one + src.extension().u8string());
    std::error_code ec;
    return fs::exists(p, ec) ? p : src;
}

bool unpack_rar(const fs::path& given, const fs::path& dir, std::string& err) {
    const fs::path src = first_part(given);
    std::wstring arc = src.wstring(), dest = dir.wstring();
    RAROpenArchiveDataEx od{};
    od.ArcNameW = arc.data();
    od.OpenMode = RAR_OM_EXTRACT;
    HANDLE h = RAROpenArchiveEx(&od);
    if (!h || od.OpenResult != ERAR_SUCCESS) {
        if (h) RARCloseArchive(h);
        err = od.OpenResult == ERAR_MISSING_PASSWORD || od.OpenResult == ERAR_BAD_PASSWORD
            ? "the RAR file is password-protected" : "not a readable RAR file";
        return false;
    }
    bool ok = true;
    RARHeaderDataEx hd{};
    int r;
    while ((r = RARReadHeaderEx(h, &hd)) == ERAR_SUCCESS) {
        // UnRAR keeps the member's folders and refuses names leading outside dest
        const int pr = RARProcessFileW(h, RAR_EXTRACT, dest.data(), nullptr);
        if (pr != ERAR_SUCCESS) {
            err = pr == ERAR_MISSING_PASSWORD || pr == ERAR_BAD_PASSWORD ? "the RAR file is password-protected"
                : pr == ERAR_EOPEN ? "a later part of this multi-part RAR is missing (keep all the .partN.rar files together)"
                : pr == ERAR_EWRITE ? "writing the unpacked disc failed (disk full?)"
                : "unpacking the RAR file failed (damaged?)";
            ok = false; break;
        }
    }
    if (ok && r != ERAR_END_ARCHIVE) {
        err = r == ERAR_EOPEN ? "a later part of this multi-part RAR is missing (keep all the .partN.rar files together)"
            : "reading the RAR file failed (damaged?)";
        ok = false;
    }
    RARCloseArchive(h);
    return ok;
}

} // namespace tdo
