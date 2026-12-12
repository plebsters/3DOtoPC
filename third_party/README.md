# third_party

Libraries that read discs packed in CHD, ZIP, 7z and RAR files. They are built from
the sources here by `CMakeLists.txt` (nothing is downloaded at build time, and none
of them makes network connections). `NOTICES.txt` collects their licences and is
shipped next to the app as `THIRD-PARTY-NOTICES.txt`.

| Folder | What | Version | Licence |
|---|---|---|---|
| `libchdr/` | CHD reading, with its `deps/` miniz (zlib, also used for ZIP) and zstd decompressor, and dr_flac | see `libchdr/VERSION.txt` | BSD-3-Clause; miniz MIT; zstd BSD; dr_flac public domain |
| `lzma/` | LZMA SDK C decoder: 7z archives, and LZMA for libchdr (one copy for both) | `lzma/VERSION.txt` | public domain |
| `unrar/` | UnRAR, built as a static library through its DLL interface (`dll.hpp`) | `unrar/VERSION.txt` | UnRAR freeware licence (`unrar/LICENSE.txt`) |

Changes from upstream: libchdr's own copy of the LZMA SDK is not included;
`libchdr/deps/lzma-26.02/include/LzmaDec.h` only forwards to `lzma/LzmaDec.h`.
Licence files were added for miniz and zstd (taken from their projects).

UnRAR's licence asks for this paragraph in the documentation:

> UnRAR source code may be used in any software to handle RAR archives without
> limitations free of charge, but cannot be used to develop RAR (WinRAR) compatible
> archiver and to re-create RAR compression algorithm, which is proprietary.
> Distribution of modified UnRAR source code in separate form or as a part of other
> software is permitted, provided that full text of this paragraph, starting from
> "UnRAR source code" words, is included in license, or in documentation if license
> is not available, and in source code comments of resulting package.
