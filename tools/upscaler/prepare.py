"""Adapt Real-ESRGAN-ncnn-vulkan's build to a current ncnn, without the Vulkan SDK.

    python prepare.py <real-esrgan-ncnn-vulkan>/src

Real-ESRGAN-ncnn-vulkan (MIT, last changed 2022) is built with ncnn 20261020
(BSD-3-Clause) instead of the 2022 ncnn its release was made with: the 2022
build made an RTX 5080's driver drop the device ("vkQueueSubmit failed -4").
A current ncnn loads Vulkan itself (simplevk) and compiles its shaders with
its own glslang, so the SDK isn't needed; the four small shaders of
Real-ESRGAN are compiled once from the .comp sources with glslangValidator
and kept in spv/ (prepare.py --make-spv regenerates them).

Changes to src/CMakeLists.txt: no find_package(Vulkan)/Vulkan_LIBRARY, the
shaders from spv/, ncnn's default layer list, no -static-libstdc++ with MSVC.
One fix to src/main.cpp (Windows): the model's scale was given to swprintf
"%s" as a std::string object, which is undefined behaviour; now a wide string.
And the processor path, -g -1 (cpu_path.py): runs without the graphics card.
The preprocess shaders clamp their reads into the picture (fix_shaders): for
pictures thinner than the padding they read past the picture's memory.
Nothing else.
"""
import os
import re
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SPV = os.path.join(HERE, "spv")
SHADERS = ["realesrgan_preproc", "realesrgan_postproc", "realesrgan_preproc_tta", "realesrgan_postproc_tta"]
VARIANTS = [("", []), ("_fp16s", ["-DNCNN_fp16_storage=1"]), ("_int8s", ["-DNCNN_fp16_storage=1", "-DNCNN_int8_storage=1"])]


def fix_shaders(src):
    # The preprocess shaders mirror at the picture's edges with abs(); for a picture
    # thinner than the padding (10 pixels: Need for Speed's thin strips) that still
    # lands outside it and reads past the picture's memory, which a strict graphics
    # driver can answer by dropping the device. Clamped into the picture afterwards.
    for s in ("realesrgan_preproc", "realesrgan_preproc_tta"):
        p = os.path.join(src, s + ".comp")
        t = open(p, encoding="utf-8").read()
        old = "    y = (p.h - 1) - abs(y - (p.h - 1));\n"
        if "clamp(x, 0, p.w - 1)" not in t:
            if t.count(old) != 1:
                sys.exit(f"prepare.py: {s}.comp didn't look as expected")
            t = t.replace(old, old + "    x = clamp(x, 0, p.w - 1);\n    y = clamp(y, 0, p.h - 1);\n")
            open(p, "w", encoding="utf-8").write(t)


def make_spv(src):
    fix_shaders(src)
    os.makedirs(SPV, exist_ok=True)
    for s in SHADERS:
        for suffix, defs in VARIANTS:
            out = os.path.join(SPV, f"{s}{suffix}.spv.hex.h")
            subprocess.check_call(["glslangValidator", *defs, "-V", "-s", "-x", "-o", out, os.path.join(src, s + ".comp")])
    print(f"{len(SHADERS) * len(VARIANTS)} shaders into {SPV}")


def fix_main(src):
    # Windows only: the scale was passed to swprintf("%s") as a std::string object
    # (undefined behaviour MSVC lets through; clang refuses it). A wide C string instead.
    p = os.path.join(src, "main.cpp")
    t = open(p, encoding="utf-8").read()
    bad = 'modelname.c_str(), std::to_string(scale));'
    if bad in t:
        t = t.replace(bad, 'modelname.c_str(), std::to_wstring(scale).c_str());')
    # The model paths: "%ls" (a wide string with MSVC and MinGW alike) for "%s"
    # (wide with MSVC, narrow with MinGW's ISO printf).
    t = re.sub(r'swprintf\((\w+), 256, L"([^"]*)"', lambda m: f'swprintf({m.group(1)}, 256, L"{m.group(2).replace("%s", "%ls")}"', t)
    open(p, "w", encoding="utf-8").write(t)
    print("main.cpp: swprintf with wide strings")


def patch(src):
    fix_main(src)
    fix_shaders(src)   # the sources match spv/ (made from the fixed ones)
    sys.path.insert(0, HERE)
    import cpu_path
    cpu_path.add_cpu(src)
    p = os.path.join(src, "CMakeLists.txt")
    t = open(p, encoding="utf-8").read()
    if "3DO to PC" in t:
        print("already prepared")
        return
    t = t.replace("find_package(Vulkan REQUIRED)", "# 3DO to PC: no Vulkan SDK (ncnn's simplevk loads Vulkan)")
    t = t.replace("set(REALESRGAN_LINK_LIBRARIES ncnn webp ${Vulkan_LIBRARY})", "set(REALESRGAN_LINK_LIBRARIES ncnn webp)")
    t = t.replace("target_link_libraries(realesrgan-ncnn-vulkan ${REALESRGAN_LINK_LIBRARIES} -static-libstdc++)",
                  "if(MSVC)\n  target_link_libraries(realesrgan-ncnn-vulkan ${REALESRGAN_LINK_LIBRARIES})\nelse()\n"
                  "  target_link_libraries(realesrgan-ncnn-vulkan ${REALESRGAN_LINK_LIBRARIES} -static-libstdc++)\nendif()")
    # ncnn's own defaults for which layers to build: the 2022 list turns off layers
    # that newer layers need (rmsnorm uses layernorm's shaders).
    t = re.sub(r'    option\(WITH_LAYER_\w+ "" (?:ON|OFF)\)\n', "", t)
    # Shaders: the precompiled ones instead of compiling with the SDK's glslangValidator.
    t = re.sub(r"compile_shader\(realesrgan_\w+\.comp\)\n", "", t)
    t = t.replace("add_custom_target(generate-spirv DEPENDS ${SHADER_SPV_HEX_FILES})",
                  f'include_directories("{SPV.replace(os.sep, "/")}")\nadd_custom_target(generate-spirv)')
    open(p, "w", encoding="utf-8").write(t)
    if "find_package(Vulkan REQUIRED)" in t or "${Vulkan_LIBRARY}" in t or "compile_shader(realesrgan" in t:
        sys.exit("prepare.py: CMakeLists.txt didn't look as expected")
    print("CMakeLists.txt prepared")


if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    if sys.argv[1] == "--make-spv":
        make_spv(sys.argv[2])
    else:
        patch(sys.argv[1])
