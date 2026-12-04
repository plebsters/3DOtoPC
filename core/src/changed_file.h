// changed_file.h - an output file that is written only when its contents change.
//
// Re-converting a game (after updating 3DO to PC, or in a batch re-test) used
// to rewrite every generated source file, so the compiler rebuilt the whole
// game even when its translated code was the same as last time: most of a
// batch re-test of the library was spent compiling code that had not changed.
// Files written through ChangedFile keep their old date when the new text is
// identical, so Ninja only rebuilds what really changed (usually nothing but
// the link against a new runtime). TDO_OLD_WRITE_ALL=1 writes every file again.
#pragma once
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>

namespace tdo {

// Writes `text` to `path` unless the file already holds exactly that text.
// Returns true if the file was written, false if it was left alone (or failed).
inline bool write_if_changed(const std::filesystem::path& path, const std::string& text, bool* failed = nullptr) {
    static const bool always = std::getenv("TDO_OLD_WRITE_ALL") != nullptr;
    if (failed) *failed = false;
    if (!always) {
        std::ifstream in(path, std::ios::binary);
        if (in) {
            in.seekg(0, std::ios::end);
            const std::streamoff n = in.tellg();
            if (n == std::streamoff(text.size())) {
                in.seekg(0);
                std::string old(size_t(n), '\0');
                if (in.read(&old[0], n) && old == text) return false;
            }
        }
    }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
    out.close();
    if (!out && failed) *failed = true;
    return bool(out);
}

// A drop-in for std::ofstream: collects the text and writes it on close().
class ChangedFile {
public:
    ChangedFile() = default;
    explicit ChangedFile(const std::filesystem::path& p) { open(p); }
    ~ChangedFile() { close(); }
    ChangedFile(const ChangedFile&) = delete;
    ChangedFile& operator=(const ChangedFile&) = delete;

    void open(const std::filesystem::path& p) { close(); path_ = p; buf_.str(std::string()); buf_.clear(); open_ = true; failed_ = false; }
    bool is_open() const { return open_; }
    // Returns true if the file on disk changed.
    bool close() {
        if (!open_) return false;
        open_ = false;
        return write_if_changed(path_, buf_.str(), &failed_);
    }
    bool failed() const { return failed_; }
    template <class T> ChangedFile& operator<<(const T& v) { buf_ << v; return *this; }

private:
    std::filesystem::path path_;
    std::ostringstream buf_;
    bool open_ = false, failed_ = false;
};

} // namespace tdo
