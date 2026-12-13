realesrgan-ncnn-vulkan.exe for 3DO to PC's HD textures
=======================================================

Real-ESRGAN ncnn Vulkan (https://github.com/xinntao/Real-ESRGAN-ncnn-vulkan, MIT,
commit 37026f49824c5cf84062e7c6a5dd71445dcf610f) built from source with ncnn 20261020
(https://github.com/Tencent/ncnn, BSD-3-Clause, commit 7e36d25cb153092ba87a60530455c7376fedf452)
by 3DO to PC's .github/workflows/upscaler.yml. The only change to the program's source
is its build file (tools/upscaler/prepare.py: no Vulkan SDK needed, ncnn's default
layers, precompiled shaders). vcomp140.dll is Microsoft's OpenMP runtime
(redistributable). The licences are in NOTICES.txt next to the launcher's copy.

Used by the official build's models (Real-ESRGAN v0.2.5.0 release); same options:
    realesrgan-ncnn-vulkan -i in -o out -n realesrgan-x4plus -s 4 -f png
