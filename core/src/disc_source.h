// disc_source.h - discs packed in a CHD, ZIP, 7z or RAR file.
//
// The converter reads disc images (.iso/.bin/.img, or a .cue naming one) and
// folders of disc files. A packed disc is unpacked first into a temporary
// folder, and the rest of the conversion reads the image found there; the
// folder is deleted when the UnpackedDisc goes away.
//
//   CHD   the first data track, as an .iso of 2048-byte sectors
//   ZIP, 7z, RAR   the disc files inside (.cue, .iso, .bin, .img; a .chd inside
//                  is unpacked too); a .cue is preferred, else the largest image
#pragma once
#include <filesystem>
#include <functional>
#include <string>

namespace tdo {

// True for a .chd, .zip, .7z or .rar file (by extension).
bool is_packed_disc(const std::filesystem::path& p);

class UnpackedDisc {
public:
    using Log = std::function<void(const std::string&)>;
    UnpackedDisc() = default;
    UnpackedDisc(const UnpackedDisc&) = delete;
    UnpackedDisc& operator=(const UnpackedDisc&) = delete;
    ~UnpackedDisc();

    // Unpacks `packed` into a new folder inside `work_dir` (the system's
    // temporary folder when empty). On success path() is the image or .cue to
    // convert. With `keep`, the files go into `work_dir` itself and stay there
    // afterwards (the CLI's unpack command).
    bool open(const std::filesystem::path& packed, std::string& err, const Log& log = {},
              const std::filesystem::path& work_dir = {}, bool keep = false);
    const std::filesystem::path& path() const { return image_; }
    // Deletes the unpacked files now (unless kept), instead of at destruction.
    void close();
    const std::filesystem::path& folder() const { return dir_; }

private:
    std::filesystem::path dir_, image_;
    bool keep_ = false;
};

} // namespace tdo
