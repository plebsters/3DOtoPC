/* ref_runner: runs a 3DO disc in the Opera emulator core (libretro) without a
 * window and records what the comparison tool needs, in the same form as a
 * converted game run with TDORT_RECORD:
 *
 *   frames.tsv   one line per video frame: frame number and a hash of the picture
 *   thumbs.bin   40x30 RGB thumbnail of every frame (3600 bytes each)
 *   sound.wav    the sound, 44100 Hz stereo 16-bit
 *   snap_<n>.bmp full pictures of the frames asked for with --snap
 *   reads.tsv    with --reads: every read of the disc image (frame, byte offset, length)
 *   dram.bin, vram.bin  the core's memory after the frame given with --dump N
 *                (32-bit words in the host's byte order)
 *
 * Buttons are given as for TDORT_PRESS ("1900-1906:P,2100:A"; U D L R A B C P X l r),
 * shifted by --offset frames (the BIOS boot takes a few seconds the converted
 * game doesn't have).
 *
 *   ref_runner <core.so> <disc> <out dir> --system <dir with the BIOS>
 *              [--frames N] [--press SPEC] [--offset N] [--snap 300,600] [--dump N] [--reads] [--video raw.rgb|-]
 *
 * Builds on Linux (dlopen, the .so core) and Windows (LoadLibrary, the .dll
 * core RetroArch downloads).
 *              [--opt key=value ...] [--control]
 *
 * --control: the buttons come from commands on stdin instead (compare.py
 * places each press where the console's picture matches the converted
 * game's), one a line, each answered with a line on stdout:
 *   run N MASK   run until frame N holding MASK (bit 0 U .. 10 r)  -> "at N"
 *   save         remember this moment (the emulator and the recordings) -> "saved N"
 *   load         go back to it; what was recorded since is dropped  -> "at N"
 *   end          finish the recording as usual
 *
 * The emulator is the reference only; nothing of it goes into 3DO to PC.
 */
#ifdef _WIN32
#include <direct.h>
#include <fcntl.h>
#include <io.h>
#define TRUNCATE(f, n) _chsize_s(_fileno(f), (__int64)(n))
#include <windows.h>
#define MKDIR(p) _mkdir(p)
static void *dl_open(const char *path) { return (void *)LoadLibraryA(path); }
static void *dl_sym(void *lib, const char *name) { return (void *)GetProcAddress((HMODULE)lib, name); }
static const char *dl_error(void) { return "LoadLibrary failed (is it the 64-bit Windows Opera core, opera_libretro.dll?)"; }
#else
#include <dlfcn.h>
#include <sys/stat.h>
#include <unistd.h>
#define TRUNCATE(f, n) do { if (ftruncate(fileno(f), (off_t)(n))) {} } while (0)
#define MKDIR(p) mkdir(p, 0755)
static void *dl_open(const char *path) { return dlopen(path, RTLD_NOW | RTLD_LOCAL); }
static void *dl_sym(void *lib, const char *name) { return dlsym(lib, name); }
static const char *dl_error(void) { return dlerror(); }
#endif
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "libretro.h"

#define TW 40
#define TH 30
#define MAX_OPTS 64
#define MAX_PRESS 4096
#define MAX_SNAP 1024

static const char *g_system = ".", *g_out = ".";
static const char *g_opt_key[MAX_OPTS], *g_opt_val[MAX_OPTS];
static int g_nopts;
static enum retro_pixel_format g_fmt = RETRO_PIXEL_FORMAT_0RGB1555;
static long g_frame;               /* frame being run */
static FILE *g_frames, *g_thumbs, *g_wav, *g_video;
static uint64_t g_samples;
static struct { long a, b; unsigned mask; } g_press[MAX_PRESS];
static int g_npress;
static long g_snap[MAX_SNAP];
static int g_nsnap;
static long g_dump = -1;
static bool g_want_reads;   /* --reads: log the disc image's reads to reads.tsv */   /* --dump N: write dram.bin and vram.bin after frame N */
static long g_offset;
static bool g_control;             /* --control: buttons from stdin */
static unsigned g_mask;            /* the buttons held, in --control mode */

/* 3DO buttons as Opera maps the joypad: A=Y, B=B, C=A, P=Start, X=Select. */
enum { BU, BD, BL, BR, BA, BB, BC, BP, BX, BLT, BRT };
static int libretro_id(int b)
{
    switch (b) {
    case BU: return RETRO_DEVICE_ID_JOYPAD_UP;    case BD: return RETRO_DEVICE_ID_JOYPAD_DOWN;
    case BL: return RETRO_DEVICE_ID_JOYPAD_LEFT;  case BR: return RETRO_DEVICE_ID_JOYPAD_RIGHT;
    case BA: return RETRO_DEVICE_ID_JOYPAD_Y;     case BB: return RETRO_DEVICE_ID_JOYPAD_B;
    case BC: return RETRO_DEVICE_ID_JOYPAD_A;     case BP: return RETRO_DEVICE_ID_JOYPAD_START;
    case BX: return RETRO_DEVICE_ID_JOYPAD_SELECT;
    case BLT: return RETRO_DEVICE_ID_JOYPAD_L;    case BRT: return RETRO_DEVICE_ID_JOYPAD_R;
    }
    return -1;
}

static void parse_press_list(const char *s);

/* --press SPEC, or --press @file: presses one or more a line, "#" starting a
   comment (what a 3DO to PC recording holds). */
static void parse_press(const char *s)
{
    if (*s != '@') { parse_press_list(s); return; }
    FILE *f = fopen(s + 1, "rb");
    if (!f) { fprintf(stderr, "cannot read %s\n", s + 1); return; }
    char line[512];
    while (fgets(line, sizeof line, f)) {
        char *h = strchr(line, '#');
        if (h) *h = 0;
        for (char *c = line; *c; ++c) if (*c == ' ' || *c == '\t' || *c == '\r' || *c == '\n') *c = ',';
        char *w = line, *c = line;             /* drop empty items: ",,", leading "," */
        for (; *c; ++c) if (*c != ',' || (w > line && w[-1] != ',')) *w++ = *c;
        *w = 0;
        parse_press_list(line);
    }
    fclose(f);
}

static void parse_press_list(const char *s)
{
    while (*s && g_npress < MAX_PRESS) {
        char *end;
        long a = strtol(s, &end, 10), b = a;
        if (end == s) break;
        s = end;
        if (*s == '-') { b = strtol(s + 1, &end, 10); s = end; }
        unsigned mask = 0;
        if (*s == ':') {
            for (++s; *s && *s != ','; ++s) {
                const char *k = strchr("UDLRABCPXlr", *s);
                if (k) mask |= 1u << (k - "UDLRABCPXlr");
            }
        }
        g_press[g_npress].a = a; g_press[g_npress].b = b; g_press[g_npress].mask = mask; ++g_npress;
        if (*s == ',') ++s;
    }
}

static unsigned held(long frame)
{
    unsigned m = 0;
    frame -= g_offset;
    for (int i = 0; i < g_npress; ++i)
        if (frame >= g_press[i].a && frame <= g_press[i].b) m |= g_press[i].mask;
    return m;
}

static void log_cb(enum retro_log_level level, const char *fmt, ...)
{
    if (level < RETRO_LOG_WARN && !getenv("REF_VERBOSE")) return;
    va_list ap; va_start(ap, fmt); vfprintf(stderr, fmt, ap); va_end(ap);
}


/* --reads: a file interface for the core that logs every read of the disc
 * image (frame, byte offset, length) to reads.tsv, so the files a game reads
 * on the console can be listed (tools/reference/disc_reads.py) and compared
 * with the converted game's own log. */
static FILE *g_reads;
#ifndef _WIN32
#include <dirent.h>
#include <errno.h>
#include <strings.h>
struct retro_vfs_file_handle { FILE *f; char *path; int disc; };
struct retro_vfs_dir_handle { DIR *d; struct dirent *e; char *dir; };
static const char *vfs_get_path(struct retro_vfs_file_handle *h) { return h->path; }
static struct retro_vfs_file_handle *vfs_open(const char *path, unsigned mode, unsigned hints)
{
    (void)hints;
    const char *m = (mode & RETRO_VFS_FILE_ACCESS_WRITE) ? ((mode & RETRO_VFS_FILE_ACCESS_READ) ? ((mode & RETRO_VFS_FILE_ACCESS_UPDATE_EXISTING) ? "r+b" : "w+b") : ((mode & RETRO_VFS_FILE_ACCESS_UPDATE_EXISTING) ? "r+b" : "wb")) : "rb";
    FILE *f = fopen(path, m);
    if (!f) return NULL;
    struct retro_vfs_file_handle *h = calloc(1, sizeof *h);
    h->f = f; h->path = strdup(path);
    const char *dot = strrchr(path, '.');
    h->disc = dot && (!strcasecmp(dot, ".iso") || !strcasecmp(dot, ".bin") || !strcasecmp(dot, ".img"));
    return h;
}
static int vfs_close(struct retro_vfs_file_handle *h) { int r = fclose(h->f); free(h->path); free(h); return r; }
static int64_t vfs_size(struct retro_vfs_file_handle *h) { long p = ftell(h->f); fseek(h->f, 0, SEEK_END); long n = ftell(h->f); fseek(h->f, p, SEEK_SET); return n; }
static int64_t vfs_tell(struct retro_vfs_file_handle *h) { return ftello(h->f); }
static int64_t vfs_seek(struct retro_vfs_file_handle *h, int64_t off, int whence)
{
    int w = whence == RETRO_VFS_SEEK_POSITION_CURRENT ? SEEK_CUR : whence == RETRO_VFS_SEEK_POSITION_END ? SEEK_END : SEEK_SET;
    return fseeko(h->f, off, w) == 0 ? ftello(h->f) : -1;
}
static int64_t vfs_read(struct retro_vfs_file_handle *h, void *s, uint64_t len)
{
    int64_t at = ftello(h->f);
    size_t n = fread(s, 1, len, h->f);
    if (h->disc && g_reads && n) fprintf(g_reads, "%ld\t%lld\t%zu\n", g_frame, (long long)at, n);
    return (int64_t)n;
}
static int64_t vfs_write(struct retro_vfs_file_handle *h, const void *s, uint64_t len) { return (int64_t)fwrite(s, 1, len, h->f); }
static int vfs_flush(struct retro_vfs_file_handle *h) { return fflush(h->f); }
static int vfs_remove(const char *p) { return remove(p); }
static int vfs_rename(const char *a, const char *b) { return rename(a, b); }
static int64_t vfs_truncate(struct retro_vfs_file_handle *h, int64_t n) { fflush(h->f); return ftruncate(fileno(h->f), n); }
static int vfs_stat(const char *path, int32_t *size)
{
    struct stat st; if (stat(path, &st) != 0) return 0;
    if (size) *size = (int32_t)st.st_size;
    return RETRO_VFS_STAT_IS_VALID | (S_ISDIR(st.st_mode) ? RETRO_VFS_STAT_IS_DIRECTORY : 0);
}
static int vfs_mkdir(const char *d) { return mkdir(d, 0755) == 0 ? 0 : (errno == EEXIST ? -2 : -1); }
static struct retro_vfs_dir_handle *vfs_opendir(const char *d, bool hidden)
{
    (void)hidden; DIR *dd = opendir(d); if (!dd) return NULL;
    struct retro_vfs_dir_handle *h = calloc(1, sizeof *h); h->d = dd; h->dir = strdup(d); return h;
}
static bool vfs_readdir(struct retro_vfs_dir_handle *h) { return (h->e = readdir(h->d)) != NULL; }
static const char *vfs_dirent_name(struct retro_vfs_dir_handle *h) { return h->e ? h->e->d_name : NULL; }
static bool vfs_dirent_is_dir(struct retro_vfs_dir_handle *h)
{
    if (!h->e) return false;
    char p[4096]; snprintf(p, sizeof p, "%s/%s", h->dir, h->e->d_name);
    struct stat st; return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}
static int vfs_closedir(struct retro_vfs_dir_handle *h) { int r = closedir(h->d); free(h->dir); free(h); return r; }
static struct retro_vfs_interface g_vfs = {
    vfs_get_path, vfs_open, vfs_close, vfs_size, vfs_tell, vfs_seek, vfs_read, vfs_write, vfs_flush, vfs_remove, vfs_rename,
    vfs_truncate, vfs_stat, vfs_mkdir, vfs_opendir, vfs_readdir, vfs_dirent_name, vfs_dirent_is_dir, vfs_closedir,
};
#endif

static bool env_cb(unsigned cmd, void *data)
{
    switch (cmd) {
    case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
    case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY:
        *(const char **)data = cmd == RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY ? g_system : g_out;
        return true;
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
        g_fmt = *(const enum retro_pixel_format *)data;
        return true;
    case RETRO_ENVIRONMENT_GET_VARIABLE: {
        struct retro_variable *v = data;
        for (int i = 0; i < g_nopts; ++i)
            if (strcmp(v->key, g_opt_key[i]) == 0) { v->value = g_opt_val[i]; return true; }
        v->value = NULL;
        return false;
    }
    case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
        *(bool *)data = false;
        return true;
    case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
        ((struct retro_log_callback *)data)->log = log_cb;
        return true;
    case RETRO_ENVIRONMENT_GET_CAN_DUPE:
        *(bool *)data = true;
        return true;
#ifndef _WIN32
    case RETRO_ENVIRONMENT_GET_VFS_INTERFACE: {
        struct retro_vfs_interface_info *vi = data;
        if (!g_reads || vi->required_interface_version > 3) return false;
        vi->required_interface_version = 3; vi->iface = &g_vfs;
        return true;
    }
#endif
    case RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION:
        *(unsigned *)data = 0;     /* we answer GET_VARIABLE only */
        return true;
    default:
        return false;
    }
}

static void to_rgb(const void *data, unsigned x, unsigned y, size_t pitch, uint8_t rgb[3])
{
    const uint8_t *row = (const uint8_t *)data + y * pitch;
    if (g_fmt == RETRO_PIXEL_FORMAT_XRGB8888) {
        uint32_t p = ((const uint32_t *)row)[x];
        rgb[0] = p >> 16; rgb[1] = p >> 8; rgb[2] = p;
    } else if (g_fmt == RETRO_PIXEL_FORMAT_RGB565) {
        uint16_t p = ((const uint16_t *)row)[x];
        rgb[0] = ((p >> 11) & 31) * 255 / 31; rgb[1] = ((p >> 5) & 63) * 255 / 63; rgb[2] = (p & 31) * 255 / 31;
    } else {
        uint16_t p = ((const uint16_t *)row)[x];
        rgb[0] = ((p >> 10) & 31) * 255 / 31; rgb[1] = ((p >> 5) & 31) * 255 / 31; rgb[2] = (p & 31) * 255 / 31;
    }
}

static void write_bmp(const char *path, const void *data, unsigned w, unsigned h, size_t pitch)
{
    FILE *f = fopen(path, "wb");
    if (!f) return;
    unsigned rowb = (w * 3 + 3) & ~3u, size = 54 + rowb * h;
    uint8_t hd[54] = {'B', 'M'};
    #define PUT32(o, v) do { hd[o] = (v); hd[o+1] = (v) >> 8; hd[o+2] = (v) >> 16; hd[o+3] = (v) >> 24; } while (0)
    PUT32(2, size); PUT32(10, 54); PUT32(14, 40); PUT32(18, w); PUT32(22, h);
    hd[26] = 1; hd[28] = 24; PUT32(34, rowb * h);
    fwrite(hd, 1, 54, f);
    uint8_t *line = calloc(1, rowb);
    for (unsigned y = h; y-- > 0;) {
        for (unsigned x = 0; x < w; ++x) {
            uint8_t c[3]; to_rgb(data, x, y, pitch, c);
            line[x * 3] = c[2]; line[x * 3 + 1] = c[1]; line[x * 3 + 2] = c[0];
        }
        fwrite(line, 1, rowb, f);
    }
    free(line);
    fclose(f);
}

static const void *g_last; static unsigned g_lw, g_lh; static size_t g_lp;
static uint8_t *g_lastcopy;

static void video_cb(const void *data, unsigned w, unsigned h, size_t pitch)
{
    if (!data) {                     /* duplicate of the previous frame */
        data = g_lastcopy; w = g_lw; h = g_lh; pitch = g_lp;
        if (!data) return;
    } else {
        g_lastcopy = realloc(g_lastcopy, pitch * h);
        memcpy(g_lastcopy, data, pitch * h);
        g_lw = w; g_lh = h; g_lp = pitch;
    }
    g_last = data;
    /* Hash of the picture (FNV-1a over RGB) and a box-filtered thumbnail. */
    uint64_t hash = 1469598103934665603ull;
    uint32_t acc[TH][TW][3]; unsigned cnt[TH][TW];
    memset(acc, 0, sizeof acc); memset(cnt, 0, sizeof cnt);
    for (unsigned y = 0; y < h; ++y)
        for (unsigned x = 0; x < w; ++x) {
            uint8_t c[3]; to_rgb(data, x, y, pitch, c);
            for (int k = 0; k < 3; ++k) { hash ^= c[k]; hash *= 1099511628211ull; }
            unsigned tx = x * TW / w, ty = y * TH / h;
            acc[ty][tx][0] += c[0]; acc[ty][tx][1] += c[1]; acc[ty][tx][2] += c[2]; ++cnt[ty][tx];
        }
    uint8_t thumb[TH][TW][3];
    for (int y = 0; y < TH; ++y)
        for (int x = 0; x < TW; ++x)
            for (int k = 0; k < 3; ++k) thumb[y][x][k] = cnt[y][x] ? acc[y][x][k] / cnt[y][x] : 0;
    fprintf(g_frames, "%ld\t%016llx\t%ux%u\n", g_frame, (unsigned long long)hash, w, h);
    fwrite(thumb, 1, sizeof thumb, g_thumbs);
    if (g_video) {                   /* raw RGB24 frames for a video encoder */
        uint8_t *line = malloc(w * 3);
        for (unsigned y = 0; y < h; ++y) {
            for (unsigned x = 0; x < w; ++x) to_rgb(data, x, y, pitch, line + x * 3);
            fwrite(line, 1, w * 3, g_video);
        }
        free(line);
    }
    for (int i = 0; i < g_nsnap; ++i)
        if (g_snap[i] == g_frame) {
            char p[4096]; snprintf(p, sizeof p, "%s/snap_%ld.bmp", g_out, g_frame);
            write_bmp(p, data, w, h, pitch);
        }
}

static size_t audio_batch_cb(const int16_t *data, size_t frames)
{
    fwrite(data, 4, frames, g_wav);
    g_samples += frames;
    return frames;
}
static void audio_cb(int16_t l, int16_t r) { int16_t s[2] = {l, r}; audio_batch_cb(s, 1); }
static void input_poll_cb(void) {}
static int16_t input_state_cb(unsigned port, unsigned device, unsigned index, unsigned id)
{
    if (port != 0 || device != RETRO_DEVICE_JOYPAD || index != 0) return 0;
    unsigned m = g_control ? g_mask : held(g_frame);
    if (id == RETRO_DEVICE_ID_JOYPAD_MASK) {
        int16_t r = 0;
        for (int b = 0; b <= BRT; ++b) if (m & (1u << b)) r |= 1 << libretro_id(b);
        return r;
    }
    for (int b = 0; b <= BRT; ++b) if ((m & (1u << b)) && libretro_id(b) == (int)id) return 1;
    return 0;
}

static void wav_header(FILE *f, uint64_t frames)
{
    uint32_t data = (uint32_t)(frames * 4);
    uint8_t h[44] = {'R','I','F','F',0,0,0,0,'W','A','V','E','f','m','t',' ',16,0,0,0,1,0,2,0,
                     0x44,0xAC,0,0, 0x10,0xB1,2,0, 4,0,16,0,'d','a','t','a'};
    uint32_t riff = data + 36;
    memcpy(h + 4, &riff, 4); memcpy(h + 40, &data, 4);
    fseek(f, 0, SEEK_SET); fwrite(h, 1, 44, f);
}

#define SYM(name) do { *(void **)&p_##name = dl_sym(core, #name); if (!p_##name) { fprintf(stderr, "core lacks %s\n", #name); return 1; } } while (0)

int main(int argc, char **argv)
{
    if (argc < 4) {
        fprintf(stderr, "usage: ref_runner <core.so> <disc> <out dir> --system DIR [--frames N] [--press SPEC]\n"
                        "                  [--offset N] [--snap 300,600] [--dump N] [--reads] [--opt key=value] [--control]\n");
        return 2;
    }
    const char *core_path = argv[1], *disc = argv[2];
    g_out = argv[3];
    long frames = 600;
    for (int i = 4; i < argc; ++i) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : "";
        if (!strcmp(a, "--system")) { g_system = v; ++i; }
        else if (!strcmp(a, "--frames")) { frames = atol(v); ++i; }
        else if (!strcmp(a, "--press")) { parse_press(v); ++i; }
        else if (!strcmp(a, "--offset")) { g_offset = atol(v); ++i; }
        else if (!strcmp(a, "--video")) {      /* "-": stdout, for a pipe into ffmpeg */
            if (!strcmp(v, "-")) {
#ifdef _WIN32
                _setmode(_fileno(stdout), _O_BINARY);
#endif
                g_video = stdout;
            } else {
                g_video = fopen(v, "wb");
            }
            ++i;
        }
        else if (!strcmp(a, "--snap")) {
            for (const char *s = v; *s && g_nsnap < MAX_SNAP;) {
                char *e; long n = strtol(s, &e, 10); if (e == s) break;
                g_snap[g_nsnap++] = n; s = *e == ',' ? e + 1 : e;
            }
            ++i;
        }
        else if (!strcmp(a, "--dump")) { g_dump = strtol(v, NULL, 10); ++i; }
        else if (!strcmp(a, "--reads")) { g_want_reads = true; }
        else if (!strcmp(a, "--control")) { g_control = true; }
        else if (!strcmp(a, "--opt") && g_nopts < MAX_OPTS) {
            char *kv = strdup(v), *eq = strchr(kv, '=');
            if (eq) { *eq = 0; g_opt_key[g_nopts] = kv; g_opt_val[g_nopts] = eq + 1; ++g_nopts; }
            ++i;
        }
        else { fprintf(stderr, "unknown option %s\n", a); return 2; }
    }
    MKDIR(g_out);
    if (g_want_reads) { char rp[4096]; snprintf(rp, sizeof rp, "%s/reads.tsv", g_out); g_reads = fopen(rp, "w"); }

    void *core = dl_open(core_path);
    if (!core) { fprintf(stderr, "%s\n", dl_error()); return 1; }
    void (*p_retro_set_environment)(retro_environment_t);
    void (*p_retro_set_video_refresh)(retro_video_refresh_t);
    void (*p_retro_set_audio_sample)(retro_audio_sample_t);
    void (*p_retro_set_audio_sample_batch)(retro_audio_sample_batch_t);
    void (*p_retro_set_input_poll)(retro_input_poll_t);
    void (*p_retro_set_input_state)(retro_input_state_t);
    void (*p_retro_init)(void);
    void (*p_retro_deinit)(void);
    bool (*p_retro_load_game)(const struct retro_game_info *);
    void (*p_retro_unload_game)(void);
    void (*p_retro_run)(void);
    void (*p_retro_get_system_av_info)(struct retro_system_av_info *);
    void (*p_retro_set_controller_port_device)(unsigned, unsigned);
    SYM(retro_set_environment); SYM(retro_set_video_refresh); SYM(retro_set_audio_sample);
    SYM(retro_set_audio_sample_batch); SYM(retro_set_input_poll); SYM(retro_set_input_state);
    SYM(retro_init); SYM(retro_deinit); SYM(retro_load_game); SYM(retro_unload_game); SYM(retro_run);
    SYM(retro_get_system_av_info); SYM(retro_set_controller_port_device);
    size_t (*p_retro_serialize_size)(void);
    bool (*p_retro_serialize)(void *, size_t);
    bool (*p_retro_unserialize)(const void *, size_t);
    SYM(retro_serialize_size); SYM(retro_serialize); SYM(retro_unserialize);
    void *(*p_retro_get_memory_data)(unsigned);
    size_t (*p_retro_get_memory_size)(unsigned);
    SYM(retro_get_memory_data); SYM(retro_get_memory_size);

    char path[4096];
    snprintf(path, sizeof path, "%s/frames.tsv", g_out); g_frames = fopen(path, "w");
    snprintf(path, sizeof path, "%s/thumbs.bin", g_out); g_thumbs = fopen(path, "wb");
    snprintf(path, sizeof path, "%s/sound.wav", g_out); g_wav = fopen(path, "wb");
    if (!g_frames || !g_thumbs || !g_wav) { fprintf(stderr, "cannot write to %s\n", g_out); return 1; }
    wav_header(g_wav, 0);

    p_retro_set_environment(env_cb);
    p_retro_init();
    p_retro_set_video_refresh(video_cb);
    p_retro_set_audio_sample(audio_cb);
    p_retro_set_audio_sample_batch(audio_batch_cb);
    p_retro_set_input_poll(input_poll_cb);
    p_retro_set_input_state(input_state_cb);
    struct retro_game_info gi = {disc, NULL, 0, NULL};
    if (!p_retro_load_game(&gi)) { fprintf(stderr, "the core could not load %s\n", disc); return 1; }
    p_retro_set_controller_port_device(0, RETRO_DEVICE_JOYPAD);
    struct retro_system_av_info av;
    p_retro_get_system_av_info(&av);
    fprintf(stderr, "ref_runner: %.3f fps, %.0f Hz sound, %ld frames\n", av.timing.fps, av.timing.sample_rate, frames);
    if (g_control) {
        /* One saved moment: the emulator's state, the frame, how far each
           recording had got, and the last picture (for duplicated frames). */
        void *st = NULL; size_t st_size = 0;
        long s_frame = 0, s_frames_off = 0, s_thumbs_off = 0, s_wav_off = 0; uint64_t s_samples = 0;
        uint8_t *s_last = NULL; unsigned sv_w = 0, sv_h = 0; size_t sv_pitch = 0;
        char line[256];
        while (fgets(line, sizeof line, stdin)) {
            long n; unsigned m;
            if (sscanf(line, "run %ld %u", &n, &m) == 2) {
                g_mask = m;
                if (n > frames) n = frames;
                for (; g_frame < n; ++g_frame) p_retro_run();
                fflush(g_frames); fflush(g_thumbs); fflush(g_wav);
                printf("at %ld\n", g_frame); fflush(stdout);
            } else if (!strncmp(line, "save", 4)) {
                fflush(g_frames); fflush(g_thumbs); fflush(g_wav);
                st_size = p_retro_serialize_size();
                st = realloc(st, st_size);
                if (!st || !p_retro_serialize(st, st_size)) { printf("error\n"); fflush(stdout); continue; }
                s_frame = g_frame; s_samples = g_samples;
                s_frames_off = ftell(g_frames); s_thumbs_off = ftell(g_thumbs); s_wav_off = ftell(g_wav);
                sv_w = g_lw; sv_h = g_lh; sv_pitch = g_lp;
                s_last = realloc(s_last, g_lastcopy ? g_lp * g_lh : 1);
                if (g_lastcopy) memcpy(s_last, g_lastcopy, g_lp * g_lh);
                printf("saved %ld\n", g_frame); fflush(stdout);
            } else if (!strncmp(line, "load", 4)) {
                if (!st || !p_retro_unserialize(st, st_size)) { printf("error\n"); fflush(stdout); continue; }
                g_frame = s_frame; g_samples = s_samples;
                fflush(g_frames); fflush(g_thumbs); fflush(g_wav);
                TRUNCATE(g_frames, s_frames_off); fseek(g_frames, s_frames_off, SEEK_SET);
                TRUNCATE(g_thumbs, s_thumbs_off); fseek(g_thumbs, s_thumbs_off, SEEK_SET);
                TRUNCATE(g_wav, s_wav_off); fseek(g_wav, s_wav_off, SEEK_SET);
                if (sv_w) {
                    g_lastcopy = realloc(g_lastcopy, sv_pitch * sv_h);
                    memcpy(g_lastcopy, s_last, sv_pitch * sv_h);
                    g_lw = sv_w; g_lh = sv_h; g_lp = sv_pitch;
                }
                printf("at %ld\n", g_frame); fflush(stdout);
            } else if (!strncmp(line, "end", 3)) {
                break;
            }
        }
        frames = g_frame;
        free(st); free(s_last);
    } else {
        for (g_frame = 0; g_frame < frames; ++g_frame) {
            p_retro_run();
            if (g_frame == g_dump) {   /* raw core memory, in the core's own byte order */
                static const unsigned ids[2] = {RETRO_MEMORY_SYSTEM_RAM, RETRO_MEMORY_VIDEO_RAM};
                static const char *names[2] = {"dram.bin", "vram.bin"};
                for (int k = 0; k < 2; ++k) {
                    char p[4096]; snprintf(p, sizeof p, "%s/%s", g_out, names[k]);
                    FILE *f = fopen(p, "wb"); void *m = p_retro_get_memory_data(ids[k]);
                    if (f && m) fwrite(m, 1, p_retro_get_memory_size(ids[k]), f);
                    if (f) fclose(f);
                }
            }
            if ((g_frame + 1) % 600 == 0) fprintf(stderr, "  frame %ld\n", g_frame + 1);
        }
    }
    p_retro_unload_game();
    p_retro_deinit();
    wav_header(g_wav, g_samples);
    fclose(g_wav); fclose(g_frames); fclose(g_thumbs);
    if (g_video && g_video != stdout) fclose(g_video);
    else if (g_video) fflush(g_video);
    snprintf(path, sizeof path, "%s/info.txt", g_out);
    FILE *inf = fopen(path, "w");
    if (inf) {
        fprintf(inf, "source\temulator\nfps\t%.6f\nframes\t%ld\nsamples\t%llu\noffset\t%ld\n", av.timing.fps, frames,
                (unsigned long long)g_samples, g_offset);
        fclose(inf);
    }
    return 0;
}
