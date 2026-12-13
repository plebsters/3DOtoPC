"""The processor path ("-g -1") for Real-ESRGAN-ncnn-vulkan, used by prepare.py.

Real-ESRGAN-ncnn-vulkan was forked from nihui's realsr-ncnn-vulkan (MIT),
which can run on the processor with -g -1; the fork kept only the Vulkan
path. This puts a processor path back, written after realsr-ncnn-vulkan's
process_cpu (without its 8-way TTA mode, -x, which 3DO to PC doesn't use):
the same tiles, padding and model, run by ncnn on the CPU. With -g -1 alone
no Vulkan instance is created at all, so the graphics card isn't touched:
on a PC where the graphics driver drops the upscaler (an RTX 5080, even on
one small picture) HD textures can still use the AI.
"""

PROCESS_CPU = r'''
// 3DO to PC: the processor path (-g -1), after realsr-ncnn-vulkan's process_cpu
// (nihui, MIT), without the TTA mode.
int RealESRGAN::process_cpu(const ncnn::Mat& inimage, ncnn::Mat& outimage) const
{
    const unsigned char* pixeldata = (const unsigned char*)inimage.data;
    const int w = inimage.w;
    const int h = inimage.h;
    const int channels = inimage.elempack;

    const int TILE_SIZE_X = tilesize;
    const int TILE_SIZE_Y = tilesize;

    ncnn::Option opt = net.opt;

    const int xtiles = (w + TILE_SIZE_X - 1) / TILE_SIZE_X;
    const int ytiles = (h + TILE_SIZE_Y - 1) / TILE_SIZE_Y;

    for (int yi = 0; yi < ytiles; yi++)
    {
        const int tile_h_nopad = std::min((yi + 1) * TILE_SIZE_Y, h) - yi * TILE_SIZE_Y;

        int in_tile_y0 = std::max(yi * TILE_SIZE_Y - prepadding, 0);
        int in_tile_y1 = std::min((yi + 1) * TILE_SIZE_Y + prepadding, h);

        for (int xi = 0; xi < xtiles; xi++)
        {
            const int tile_w_nopad = std::min((xi + 1) * TILE_SIZE_X, w) - xi * TILE_SIZE_X;

            int in_tile_x0 = std::max(xi * TILE_SIZE_X - prepadding, 0);
            int in_tile_x1 = std::min((xi + 1) * TILE_SIZE_X + prepadding, w);

            // crop tile
            ncnn::Mat in;
            if (channels == 3)
            {
#if _WIN32
                in = ncnn::Mat::from_pixels_roi(pixeldata, ncnn::Mat::PIXEL_BGR2RGB, w, h, in_tile_x0, in_tile_y0, in_tile_x1 - in_tile_x0, in_tile_y1 - in_tile_y0);
#else
                in = ncnn::Mat::from_pixels_roi(pixeldata, ncnn::Mat::PIXEL_RGB, w, h, in_tile_x0, in_tile_y0, in_tile_x1 - in_tile_x0, in_tile_y1 - in_tile_y0);
#endif
            }
            else
            {
#if _WIN32
                in = ncnn::Mat::from_pixels_roi(pixeldata, ncnn::Mat::PIXEL_BGRA2RGBA, w, h, in_tile_x0, in_tile_y0, in_tile_x1 - in_tile_x0, in_tile_y1 - in_tile_y0);
#else
                in = ncnn::Mat::from_pixels_roi(pixeldata, ncnn::Mat::PIXEL_RGBA, w, h, in_tile_x0, in_tile_y0, in_tile_x1 - in_tile_x0, in_tile_y1 - in_tile_y0);
#endif
            }

            // split alpha and preproc (0-255 to 0-1)
            ncnn::Mat in_tile;
            ncnn::Mat in_alpha_tile;
            {
                in_tile.create(in.w, in.h, 3);
                for (int q = 0; q < 3; q++)
                {
                    const float* ptr = in.channel(q);
                    float* outptr = in_tile.channel(q);
                    for (int i = 0; i < in.w * in.h; i++)
                        *outptr++ = *ptr++ * (1 / 255.f);
                }
                if (channels == 4)
                    in_alpha_tile = in.channel_range(3, 1).clone();
            }

            // border padding
            {
                int pad_top = std::max(prepadding - yi * TILE_SIZE_Y, 0);
                int pad_bottom = std::max(std::min((yi + 1) * TILE_SIZE_Y + prepadding - h, prepadding), 0);
                int pad_left = std::max(prepadding - xi * TILE_SIZE_X, 0);
                int pad_right = std::max(std::min((xi + 1) * TILE_SIZE_X + prepadding - w, prepadding), 0);

                // Mirrored (BORDER_REFLECT), as the Vulkan path's shader does; but for a tile
                // thinner than the padding mirroring reads outside it (Need for Speed's 4-pixel
                // strips crashed the upscaler), so there the edge pixels are repeated
                // (BORDER_REPLICATE). Repeating them everywhere left a flat, blocky band
                // along every picture's edges.
                const bool thin = in_tile.w <= std::max(pad_left, pad_right) || in_tile.h <= std::max(pad_top, pad_bottom);
                ncnn::Mat in_tile_padded;
                ncnn::copy_make_border(in_tile, in_tile_padded, pad_top, pad_bottom, pad_left, pad_right, thin ? 1 : 2, 0.f, net.opt);
                in_tile = in_tile_padded;
                // The transparency the same way: its upscale is read back from the same place
                // as the colours' (unpadded it was 10 pixels off, and read past its end for a
                // picture 1 pixel high).
                if (channels == 4)
                {
                    ncnn::Mat in_alpha_padded;
                    ncnn::copy_make_border(in_alpha_tile, in_alpha_padded, pad_top, pad_bottom, pad_left, pad_right, thin ? 1 : 2, 0.f, net.opt);
                    in_alpha_tile = in_alpha_padded;
                }
            }

            // the network
            ncnn::Mat out_tile;
            {
                ncnn::Extractor ex = net.create_extractor();
                ex.input("data", in_tile);
                ex.extract("output", out_tile);
            }

            ncnn::Mat out_alpha_tile;
            if (channels == 4)
            {
                if (scale == 2) bicubic_2x->forward(in_alpha_tile, out_alpha_tile, opt);
                else if (scale == 3) bicubic_3x->forward(in_alpha_tile, out_alpha_tile, opt);
                else bicubic_4x->forward(in_alpha_tile, out_alpha_tile, opt);
            }

            // postproc (0-1 to 0-255) and merge alpha
            ncnn::Mat out;
            {
                out.create(tile_w_nopad * scale, tile_h_nopad * scale, channels);
                for (int q = 0; q < 3; q++)
                {
                    float* outptr = out.channel(q);
                    for (int i = 0; i < out.h; i++)
                    {
                        const float* ptr = out_tile.channel(q).row(i + prepadding * scale) + prepadding * scale;
                        for (int j = 0; j < out.w; j++)
                            *outptr++ = std::min(std::max(*ptr++ * 255.f + 0.5f, 0.f), 255.f);
                    }
                }
                if (channels == 4)
                {
                    float* outptr = out.channel(3);
                    for (int i = 0; i < out.h; i++)
                    {
                        const float* ptr = out_alpha_tile.row(i + prepadding * scale) + prepadding * scale;
                        for (int j = 0; j < out.w; j++)
                            *outptr++ = std::min(std::max(*ptr++ + 0.5f, 0.f), 255.f);
                    }
                }
            }

            unsigned char* dst = (unsigned char*)outimage.data + yi * scale * TILE_SIZE_Y * w * scale * channels + xi * scale * TILE_SIZE_X * channels;
#if _WIN32
            out.to_pixels(dst, channels == 3 ? ncnn::Mat::PIXEL_RGB2BGR : ncnn::Mat::PIXEL_RGBA2BGRA, w * scale * channels);
#else
            out.to_pixels(dst, channels == 3 ? ncnn::Mat::PIXEL_RGB : ncnn::Mat::PIXEL_RGBA, w * scale * channels);
#endif
        }
    }

    return 0;
}
'''


def rep(t, old, new, what, count=1):
    if t.count(old) != count:
        raise SystemExit(f"prepare.py (processor path): {what} didn't look as expected")
    return t.replace(old, new)


def add_cpu(src):
    import os
    # realesrgan.h
    p = os.path.join(src, "realesrgan.h")
    t = open(p, encoding="utf-8").read()
    if "process_cpu" in t:
        return
    t = rep(t, "RealESRGAN(int gpuid, bool tta_mode = false);", "RealESRGAN(int gpuid, bool tta_mode = false, int num_threads = 1);", "realesrgan.h constructor")
    t = rep(t, "    int process(const ncnn::Mat& inimage, ncnn::Mat& outimage) const;",
            "    int process(const ncnn::Mat& inimage, ncnn::Mat& outimage) const;\n\n"
            "    int process_cpu(const ncnn::Mat& inimage, ncnn::Mat& outimage) const;", "realesrgan.h process")
    open(p, "w", encoding="utf-8").write(t)

    # realesrgan.cpp
    p = os.path.join(src, "realesrgan.cpp")
    t = open(p, encoding="utf-8").read()
    t = rep(t, '''RealESRGAN::RealESRGAN(int gpuid, bool _tta_mode)
{
    net.opt.use_vulkan_compute = true;
    net.opt.use_fp16_packed = true;
    net.opt.use_fp16_storage = true;
    net.opt.use_fp16_arithmetic = false;
    net.opt.use_int8_storage = true;
    net.opt.use_int8_arithmetic = false;

    net.set_vulkan_device(gpuid);
''', '''RealESRGAN::RealESRGAN(int gpuid, bool _tta_mode, int num_threads)
{
    if (gpuid == -1)
    {
        // 3DO to PC: the processor path, no Vulkan
        net.opt.use_vulkan_compute = false;
        net.opt.use_fp16_packed = true;
        net.opt.use_fp16_storage = false;
        net.opt.use_fp16_arithmetic = false;
        net.opt.use_int8_storage = false;
        net.opt.use_int8_arithmetic = false;
        net.opt.num_threads = num_threads;
    }
    else
    {
    net.opt.use_vulkan_compute = true;
    net.opt.use_fp16_packed = true;
    net.opt.use_fp16_storage = true;
    net.opt.use_fp16_arithmetic = false;
    net.opt.use_int8_storage = true;
    net.opt.use_int8_arithmetic = false;

    net.set_vulkan_device(gpuid);
    }
''', "realesrgan.cpp constructor")
    t = rep(t, '''    // initialize preprocess and postprocess pipeline
    {''', '''    // initialize preprocess and postprocess pipeline (3DO to PC: Vulkan only)
    if (net.opt.use_vulkan_compute)
    {''', "realesrgan.cpp load")
    t = rep(t, '''int RealESRGAN::process(const ncnn::Mat& inimage, ncnn::Mat& outimage) const
{
''', '''int RealESRGAN::process(const ncnn::Mat& inimage, ncnn::Mat& outimage) const
{
    if (!net.opt.use_vulkan_compute)
        return process_cpu(inimage, outimage);

''', "realesrgan.cpp process")
    t = t.rstrip() + "\n" + PROCESS_CPU
    open(p, "w", encoding="utf-8").write(t)

    # main.cpp
    p = os.path.join(src, "main.cpp")
    t = open(p, encoding="utf-8").read()
    t = rep(t, '''    ncnn::create_gpu_instance();

    if (gpuid.empty())''', '''    // 3DO to PC: -g -1 alone runs on the processor without creating a Vulkan instance
    bool cpu_only = !gpuid.empty();
    for (size_t i = 0; i < gpuid.size(); i++)
        if (gpuid[i] != -1) cpu_only = false;
    if (!cpu_only)
        ncnn::create_gpu_instance();

    if (gpuid.empty())''', "main.cpp gpu instance")
    t = rep(t, '''    int gpu_count = ncnn::get_gpu_count();
    for (int i=0; i<use_gpu_count; i++)
    {
        if (gpuid[i] < 0 || gpuid[i] >= gpu_count)''', '''    int gpu_count = cpu_only ? 0 : ncnn::get_gpu_count();
    for (int i=0; i<use_gpu_count; i++)
    {
        if (gpuid[i] < -1 || gpuid[i] >= gpu_count)''', "main.cpp gpu check")
    t = rep(t, '''        int gpu_queue_count = ncnn::get_gpu_info(gpuid[i]).compute_queue_count();
        jobs_proc[i] = std::min(jobs_proc[i], gpu_queue_count);
        total_jobs_proc += jobs_proc[i];''', '''        if (gpuid[i] == -1)
        {
            jobs_proc[i] = std::min(jobs_proc[i], cpu_count);
            total_jobs_proc += 1;
            continue;
        }
        int gpu_queue_count = ncnn::get_gpu_info(gpuid[i]).compute_queue_count();
        jobs_proc[i] = std::min(jobs_proc[i], gpu_queue_count);
        total_jobs_proc += jobs_proc[i];''', "main.cpp jobs")
    t = rep(t, '''        if (tilesize[i] != 0)
            continue;

        uint32_t heap_budget''', '''        if (tilesize[i] != 0)
            continue;

        if (gpuid[i] == -1)
        {
            tilesize[i] = 200;
            continue;
        }

        uint32_t heap_budget''', "main.cpp tilesize")
    t = rep(t, '''            realesrgan[i] = new RealESRGAN(gpuid[i], tta_mode);''', '''            int num_threads = gpuid[i] == -1 ? jobs_proc[i] : 1;
            realesrgan[i] = new RealESRGAN(gpuid[i], tta_mode, num_threads);''', "main.cpp constructor")
    t = rep(t, '''                for (int i=0; i<use_gpu_count; i++)
                {
                    for (int j=0; j<jobs_proc[i]; j++)''', '''                for (int i=0; i<use_gpu_count; i++)
                {
                    if (gpuid[i] == -1)
                    {
                        proc_threads[total_jobs_proc_id++] = new ncnn::Thread(proc, (void*)&ptp[i]);
                        continue;
                    }
                    for (int j=0; j<jobs_proc[i]; j++)''', "main.cpp threads")
    t = rep(t, 'gpu device to use (default=auto) can be 0,1,2 for multi-gpu', 'gpu device to use (-1=cpu, default=auto) can be 0,1,2 for multi-gpu', "main.cpp usage")
    t = rep(t, '''        }

        for (int i=0; i<use_gpu_count; i++)
        {
            delete realesrgan[i];
        }
        realesrgan.clear();
    }

    ncnn::destroy_gpu_instance();''', '''        }

        for (int i=0; i<use_gpu_count; i++)
        {
            delete realesrgan[i];
        }
        realesrgan.clear();
    }

    if (!cpu_only)
        ncnn::destroy_gpu_instance();''', "main.cpp end")
    open(p, "w", encoding="utf-8").write(t)
    print("the processor path (-g -1) added")
