# Discs packed in CHD (LZMA; zstd+FLAC with an audio track; zlib+FLAC), ZIP,
# 7z and RAR files (tests/packed/, made from the
# synthetic test disc): each must unpack to exactly test.iso, and the
# converter must read it straight from the packed file.
#   -DCONVERTER_EXE=... -DISO=test.iso -DPACKED=tests/packed -DOUT=work folder
file(REMOVE_RECURSE "${OUT}")
file(MAKE_DIRECTORY "${OUT}")
file(MD5 "${ISO}" want)
foreach(f test.chd test_raw.chd test_zlib.chd test.zip test.7z test.rar)
    set(dest "${OUT}/${f}")
    execute_process(COMMAND "${CONVERTER_EXE}" unpack "${PACKED}/${f}" "${dest}"
        RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "${f}: unpack failed (${rc}): ${out}${err}")
    endif()
    file(GLOB_RECURSE imgs "${dest}/*.iso")
    list(LENGTH imgs n)
    if(NOT n EQUAL 1)
        message(FATAL_ERROR "${f}: expected one .iso, found: ${imgs}")
    endif()
    file(MD5 "${imgs}" got)
    if(NOT got STREQUAL want)
        message(FATAL_ERROR "${f}: unpacked image differs from test.iso")
    endif()
    string(REGEX MATCH "Image: [^\n]*\\.cue" cue "${out}")
    if(NOT f MATCHES "\\.chd$" AND cue STREQUAL "")
        message(FATAL_ERROR "${f}: the .cue inside wasn't chosen: ${out}")
    endif()
    # read straight from the packed file; its temporary folder must go away
    execute_process(COMMAND "${CONVERTER_EXE}" inspect "${PACKED}/${f}"
        RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT rc EQUAL 0 OR NOT out MATCHES "LaunchMe")
        message(FATAL_ERROR "${f}: inspect failed (${rc}): ${out}${err}")
    endif()
    string(REGEX MATCH "-> ([^\n]*tdo_disc_[0-9a-f]+)" m "${out}")
    if(CMAKE_MATCH_1 AND EXISTS "${CMAKE_MATCH_1}")
        message(FATAL_ERROR "${f}: temporary folder left behind: ${CMAKE_MATCH_1}")
    endif()
    message(STATUS "${f}: ok")
endforeach()
