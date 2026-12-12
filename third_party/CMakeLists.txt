# Libraries that read compressed and archived disc images: CHD (libchdr), ZIP
# (miniz, which libchdr brings), 7z (the LZMA SDK) and RAR (UnRAR). All are
# built from the sources here, so the converter needs nothing installed and
# makes no network connections. Licences are next to each library.

# --- LZMA SDK: the 7z decoder, and LZMA for libchdr (one copy for both) -----
# Named chdr-lzma so libchdr uses it instead of its own copy.
add_library(chdr-lzma STATIC
    lzma/7zAlloc.c lzma/7zArcIn.c lzma/7zBuf.c lzma/7zBuf2.c lzma/7zCrc.c lzma/7zCrcOpt.c
    lzma/7zDec.c lzma/7zStream.c lzma/Bcj2.c lzma/Bra.c lzma/Bra86.c lzma/BraIA64.c
    lzma/CpuArch.c lzma/Delta.c lzma/Lzma2Dec.c lzma/LzmaDec.c lzma/Ppmd7.c lzma/Ppmd7Dec.c)
target_include_directories(chdr-lzma PUBLIC lzma)
target_compile_definitions(chdr-lzma PUBLIC Z7_ST)          # single-threaded decoding
set_target_properties(chdr-lzma PROPERTIES POSITION_INDEPENDENT_CODE ON)

# --- libchdr (CHD) with its miniz (zlib) and zstd -----------------------------
# libchdr asks for CMake 3.10, which would leave MSVC's runtime choice
# (CMP0091, CMake 3.15) on the old behaviour: /MD, while 3DO to PC links the
# runtime statically (/MT). Make the new behaviour the default for it.
set(CMAKE_POLICY_DEFAULT_CMP0091 NEW)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(CHDR_WANT_TESTS OFF CACHE BOOL "" FORCE)
set(INSTALL_STATIC_LIBS OFF CACHE BOOL "" FORCE)
set(WITH_SYSTEM_ZLIB OFF CACHE BOOL "" FORCE)
set(WITH_SYSTEM_ZSTD OFF CACHE BOOL "" FORCE)
set(MINIZ_ARCHIVE_APIS ON CACHE BOOL "" FORCE)                  # miniz also reads ZIP archives
add_subdirectory(libchdr EXCLUDE_FROM_ALL)
set_target_properties(chdr-static PROPERTIES POSITION_INDEPENDENT_CODE ON)
set_target_properties(miniz PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(miniz PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/libchdr/deps/miniz-3.1.2)
if(TARGET zstd)
    set_target_properties(zstd PROPERTIES POSITION_INDEPENDENT_CODE ON)
endif()

# --- UnRAR (RAR 1.5 to 5), as a library: the objects its makefile builds for "lib"
set(UNRAR_SOURCES rar strlist strfn pathfn smallfn global file filefn filcreat
    archive arcread unicode system crypt crc rawread encname resource match timefn
    rdwrfn consio options errhnd rarvm secpassword rijndael getbits sha1 sha256
    blake2s hash extinfo extract volume list find unpack headers threadpool rs16
    cmddata ui largepage filestr scantree dll qopen)
list(TRANSFORM UNRAR_SOURCES PREPEND unrar/)
list(TRANSFORM UNRAR_SOURCES APPEND .cpp)
if(WIN32)
    list(APPEND UNRAR_SOURCES unrar/isnt.cpp unrar/motw.cpp)   # Windows-only parts (version checks, Mark of the Web)
endif()
add_library(unrar STATIC ${UNRAR_SOURCES})
target_include_directories(unrar PUBLIC unrar)
target_compile_definitions(unrar PRIVATE RARDLL SILENT _FILE_OFFSET_BITS=64 _LARGEFILE_SOURCE)
target_compile_definitions(unrar PUBLIC RARDLL)
set_target_properties(unrar PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(MSVC)
    target_compile_definitions(unrar PRIVATE UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS)
    target_compile_options(unrar PRIVATE /w /EHsc)
else()
    target_compile_options(unrar PRIVATE -w)
    find_package(Threads REQUIRED)
    target_link_libraries(unrar PUBLIC Threads::Threads)
endif()
if(WIN32)
    # what UnRAR calls in Windows: power requests, random numbers (BCrypt),
    # folders (Shell), and WMI for its system information
    target_link_libraries(unrar PUBLIC powrprof bcrypt advapi32 shell32 shlwapi ole32 oleaut32 wbemuuid)
endif()
