cmake_minimum_required(VERSION 3.16)
project(3DOtoPC C CXX)   # C: the disc unpacking libraries in third_party/
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# The C++ runtime is linked into tdocore.dll and the CLI, so they run on a PC
# without the Visual C++ Redistributable (no Visual Studio needed to use them).
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

option(TDO_BUILD_TESTS "Build tests" ON)

add_subdirectory(runtime)

# Disc unpacking (CHD, ZIP, 7z, RAR): libchdr, miniz, the LZMA SDK's 7z
# decoder and UnRAR, built from third_party/ (see third_party/README.md).
add_subdirectory(third_party)
set(TDO_DISC_LIBS chdr-static miniz chdr-lzma unrar)

set(TDO_CORE_SOURCES
    core/src/opera_fs.cpp
    core/src/disasm.cpp
    core/src/analysis.cpp
    core/src/emit_cpp.cpp
    core/src/toolchain.cpp
    core/src/pipeline.cpp
    core/src/cover.cpp
    core/src/disc_source.cpp
    core/src/disc_source_rar.cpp
    core/src/cel_extract.cpp)

# The sources' fingerprint (tdo_build_id.h), recorded in each converted game's
# game.cfg so the launcher can offer to update games an older version built.
file(GLOB_RECURSE TDO_ID_SOURCES CONFIGURE_DEPENDS
    core/src/* core/include/* runtime/src/* runtime/include/* runtime/CMakeLists.txt)
set(TDO_BUILD_ID_H ${CMAKE_BINARY_DIR}/gen/tdo_build_id.h)
add_custom_command(OUTPUT ${TDO_BUILD_ID_H}
    COMMAND ${CMAKE_COMMAND} -DROOT=${CMAKE_SOURCE_DIR} -DOUT=${TDO_BUILD_ID_H} -P ${CMAKE_SOURCE_DIR}/cmake/build_id.cmake
    DEPENDS ${TDO_ID_SOURCES} ${CMAKE_SOURCE_DIR}/cmake/build_id.cmake
    COMMENT "Fingerprinting the converter and runtime sources")
add_custom_target(tdo_build_id DEPENDS ${TDO_BUILD_ID_H})

# Static core for the CLI and tests.
add_library(tdocore STATIC ${TDO_CORE_SOURCES})
target_include_directories(tdocore PUBLIC core/include runtime/include PRIVATE ${CMAKE_BINARY_DIR}/gen)
add_dependencies(tdocore tdo_build_id)
target_link_libraries(tdocore PRIVATE ${TDO_DISC_LIBS})

# DLL for the WPF GUI (P/Invoke).
add_library(tdocore_dll SHARED ${TDO_CORE_SOURCES})
target_include_directories(tdocore_dll PUBLIC core/include runtime/include PRIVATE ${CMAKE_BINARY_DIR}/gen)
add_dependencies(tdocore_dll tdo_build_id)
target_compile_definitions(tdocore_dll PRIVATE TDO_BUILD_DLL)
target_link_libraries(tdocore_dll PRIVATE ${TDO_DISC_LIBS})
# The DLL keeps the name tdocore.dll; its MSVC import library gets its own
# name so it does not collide with the static tdocore.lib.
set_target_properties(tdocore_dll PROPERTIES OUTPUT_NAME tdocore ARCHIVE_OUTPUT_NAME tdocore_import)

add_executable(3DOtoPC_cli cli/3do_to_pc_cli.cpp cli/game_installer.cpp)
if(WIN32)
    enable_language(RC)
    target_sources(3DOtoPC_cli PRIVATE cli/cli.rc)   # the 3DO2PC icon on the .exe
endif()
set_target_properties(3DOtoPC_cli PROPERTIES OUTPUT_NAME "3DO to PC CLI")
target_link_libraries(3DOtoPC_cli PRIVATE tdocore)

# Ship runtime sources next to the tools so converted games can be built.
add_custom_command(TARGET 3DOtoPC_cli POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/runtime "$<TARGET_FILE_DIR:3DOtoPC_cli>/runtime")

if(TDO_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
