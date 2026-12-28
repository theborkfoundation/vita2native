#include <errno.h>
#include <psp2/display.h>
#include <signal.h>
#include <stdio.h>
#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>

#include "frame_profile.h"
#include "frame_skip.h"
#include "host.h"
#include "log.h"
#include "module.h"
#include "modules/SceDisplay.h"
#include "modules/SceGxm.h"
#include "modules/time_trace.h"
#include "modules/common_dialog_overlay.h"
#include "modules/fps_overlay.h"
#include "overlay.h"
#include "settings.h"
#include "util.h"

static SceDisplayFrameBuf g_vita_conf_fb;
static unsigned int g_frame_count;

/*
 * Set by SIGUSR2. The handler only raises the flag: the file is written from
 * the present path, where a whole frame exists and GL and file I/O are safe to
 * call. The next frame that reaches the display is captured and the flag is
 * cleared, so a burst of signals cannot pile up.
 */
static volatile sig_atomic_t g_screenshot_requested;

/*
 * Frame the request decided to resolve at EndScene time. A signal can arrive
 * after EndScene has already run, when the colour surface was not copied; the
 * request is then left pending and serviced one frame later, rather than
 * writing a buffer that may be many frames old.
 */
static unsigned int g_capture_frame;
static bool g_capture_frame_valid;

void SceDisplay_request_screenshot(void)
{
    g_screenshot_requested = 1;
}

/*
 * Vblank clock. Sleeping a fresh 16.67 ms per wait restarts from the wakeup
 * time, so scheduler overshoot accumulates and the game is always charged a
 * full period even when it is already late relative to the display. Keep an
 * absolute 60 Hz grid instead: a wait sleeps until the next boundary on that
 * grid, which both avoids drift and lets a late game wait less (or not at
 * all) instead of paying a full extra period every frame.
 */
#define VBLANK_PERIOD_NS 16666667ull

static uint64_t g_vblank_epoch_ns;
static HostVideo *g_video;
static bool g_video_checked;

static HostVideo *display_video(void)
{
    if (!g_video_checked) {
        g_video_checked = true;
        g_video = host_video_open();
        if (g_video)
            LOG("SceDisplay: video output %dx%d", host_video_width(g_video),
                host_video_height(g_video));
        else
            LOG("SceDisplay: no video output, frames stay headless");
    }

    return g_video;
}

#define MAX_CAPTURES 64
static long g_captures[MAX_CAPTURES];
static int g_capture_count;

/*
 * Headless frame capture. Set VITA2NATIVE_DEBUG_DUMP_PRESENTED_FRAMES to a path and optionally
 * VITA2NATIVE_DEBUG_DUMP_PRESENTED_AT to a comma-separated list of swap indices to
 * capture a BMP of the guest framebuffer. A '%u' in the path is replaced with
 * the frame index, so one run can capture a scripted sequence. This is how real
 * homebrew output is checked without a window.
 */
static void put_u16(unsigned char *p, unsigned int value)
{
    p[0] = (unsigned char)value;
    p[1] = (unsigned char)(value >> 8);
}

static void put_u32(unsigned char *p, uint32_t value)
{
    p[0] = (unsigned char)value;
    p[1] = (unsigned char)(value >> 8);
    p[2] = (unsigned char)(value >> 16);
    p[3] = (unsigned char)(value >> 24);
}

static const char *g_dump_path;
static bool g_dump_initialised;

/*
 * Reads the capture settings once and reports whether the current swap index
 * was asked for. The GPU readback below has to know before it pays for a copy,
 * so the check is separate from the writers.
 */
static bool dump_requested(void)
{
    if (!g_dump_initialised) {
        const char *at = vita2native_env_str("VITA2NATIVE_DEBUG_DUMP_PRESENTED_AT");

        g_dump_initialised = true;
        g_dump_path = vita2native_env_str("VITA2NATIVE_DEBUG_DUMP_PRESENTED_FRAMES");
        if (at) {
            char *copy = malloc(strlen(at) + 1);

            if (copy) {
                char *token;

                strcpy(copy, at);
                for (token = strtok(copy, ",");
                     token && g_capture_count < MAX_CAPTURES; token = strtok(NULL, ","))
                    g_captures[g_capture_count++] = strtol(token, NULL, 0);
                free(copy);
            }
        }
    }

    if (!g_dump_path)
        return false;
    if (g_capture_count == 0)
        return true;

    for (int i = 0; i < g_capture_count; i++) {
        if (g_captures[i] == (long)g_frame_count)
            return true;
    }

    return false;
}

bool SceDisplay_capture_wanted(void)
{
    if (g_screenshot_requested) {
        /* A requested screenshot is a capture for the frame it will land on, so
           the colour surface is resolved for it even when the copy is off. */
        g_capture_frame = g_frame_count;
        g_capture_frame_valid = true;
        return true;
    }

    return dump_requested();
}

/* A '%u' in the path is replaced with the frame index, which lets one run
   capture a whole scripted sequence. */
static void dump_file_path(char *out, size_t size)
{
    if (strchr(g_dump_path, '%'))
        snprintf(out, size, g_dump_path, g_frame_count);
    else
        snprintf(out, size, "%s", g_dump_path);
}

/* Opens `path` and writes the BMP header; the caller appends the rows,
   bottom row first, which is the order a bottom-up BMP stores them in. */
static FILE *bmp_create(const char *path, unsigned int width, unsigned int height,
                        unsigned int *row_size)
{
    unsigned char header[54];
    FILE *file;

    *row_size = (width * 3 + 3) & ~3u;

    file = fopen(path, "wb");
    if (!file)
        return NULL;

    memset(header, 0, sizeof(header));
    header[0] = 'B';
    header[1] = 'M';
    put_u32(header + 2, 54u + (uint32_t)(*row_size * height));
    put_u32(header + 10, 54);
    put_u32(header + 14, 40);
    put_u32(header + 18, width);
    put_u32(header + 22, height);
    put_u16(header + 26, 1);
    put_u16(header + 28, 24);
    put_u32(header + 34, (uint32_t)(*row_size * height));
    fwrite(header, 1, sizeof(header), file);

    return file;
}

static bool write_guest_bmp(const char *file_path, const SceDisplayFrameBuf *fb)
{
    unsigned int width;
    unsigned int height;
    unsigned int pitch;
    unsigned int row_size;
    unsigned char *row;
    FILE *file;

    if (!fb || !fb->base)
        return false;

    width = fb->width;
    height = fb->height;
    pitch = fb->pitch;
    if (width == 0 || height == 0 || pitch < width)
        return false;

    file = bmp_create(file_path, width, height, &row_size);
    if (!file)
        return false;

    row = calloc(1, row_size);
    if (!row) {
        fclose(file);
        return false;
    }

    for (unsigned int y = height; y-- > 0;) {
        const uint32_t *src = (const uint32_t *)(fb->base + (size_t)y * pitch * 4);

        for (unsigned int x = 0; x < width; x++) {
            uint32_t pixel = src[x];

            /* A8B8G8R8 is a word: R in the low byte, then G, B, A. The guest
               buffer is little-endian, so its bytes are R,G,B,A while a BMP
               row is B,G,R. */
            row[x * 3 + 0] = (unsigned char)((pixel >> 16) & 0xFF); /* B */
            row[x * 3 + 1] = (unsigned char)((pixel >> 8) & 0xFF);  /* G */
            row[x * 3 + 2] = (unsigned char)(pixel & 0xFF);         /* R */
        }
        fwrite(row, 1, row_size, file);
    }

    free(row);
    fclose(file);
    return true;
}

/*
 * A GPU-presented frame never reaches guest memory: the video layer blits the
 * render target straight to the window, so pParam->base stays black and the
 * guest-buffer writer above has nothing to write. Read the render target back
 * instead. Rows come bottom-up from GL, which is exactly the BMP order.
 */
static bool write_texture_bmp(const char *file_path, int width, int height)
{
    unsigned int row_size;
    unsigned char *row;
    uint8_t *rgba;
    FILE *file;
    bool written = false;

    if (width <= 0 || height <= 0)
        return false;

    rgba = malloc((size_t)width * (size_t)height * 4);
    if (!rgba)
        return false;

    if (!SceGxm_read_present_frame(rgba, width, height)) {
        free(rgba);
        return false;
    }

    file = bmp_create(file_path, (unsigned int)width, (unsigned int)height, &row_size);
    if (file) {
        row = calloc(1, row_size);
        if (row) {
            for (int y = 0; y < height; y++) {
                const uint8_t *src = rgba + (size_t)y * (size_t)width * 4;

                for (int x = 0; x < width; x++) {
                    row[x * 3 + 0] = src[x * 4 + 2]; /* B */
                    row[x * 3 + 1] = src[x * 4 + 1]; /* G */
                    row[x * 3 + 2] = src[x * 4 + 0]; /* R */
                }
                fwrite(row, 1, row_size, file);
            }
            free(row);
            written = true;
        }
        fclose(file);
    }

    free(rgba);
    return written;
}

static void dump_framebuffer(const SceDisplayFrameBuf *fb)
{
    char file_path[1024];

    if (!dump_requested() || !fb || !fb->base)
        return;

    dump_file_path(file_path, sizeof(file_path));
    if (write_guest_bmp(file_path, fb))
        LOG("SceDisplay: captured frame %u to %s", g_frame_count, file_path);
}

static void dump_present_texture(int width, int height)
{
    char file_path[1024];

    if (width <= 0 || height <= 0)
        return;

    dump_file_path(file_path, sizeof(file_path));
    if (write_texture_bmp(file_path, width, height))
        LOG("SceDisplay: captured GPU frame %u (%dx%d) to %s", g_frame_count, width, height,
            file_path);
}

unsigned int SceDisplay_get_frame_count(void)
{
    return g_frame_count;
}

/* Last texture handed to the presenter, to recognise a frame that would show
   exactly what is already on screen. */
static unsigned int g_present_texture;
static bool g_present_valid;
static unsigned int g_present_age = 10;
static unsigned int g_idle_presents;

static StatsOverlaySample g_pending_overlay;
static SceGxmStats g_sample_gxm_base;
static bool g_overlay_sample_pending;
static int g_last_present_w;
static int g_last_present_h;
static bool g_last_present_direct;

static uint64_t process_cpu_us(void)
{
    struct rusage ru;

    if (getrusage(RUSAGE_SELF, &ru) != 0)
        return 0;
    return ((uint64_t)ru.ru_utime.tv_sec + (uint64_t)ru.ru_stime.tv_sec) * 1000000ull +
           (uint64_t)ru.ru_utime.tv_usec + (uint64_t)ru.ru_stime.tv_usec;
}

static uint32_t process_rss_mb(void)
{
    FILE *file = fopen("/proc/self/statm", "r");
    unsigned long size_pages = 0;
    unsigned long rss_pages = 0;
    long page_size;

    if (!file)
        return 0;
    if (fscanf(file, "%lu %lu", &size_pages, &rss_pages) != 2)
        rss_pages = 0;
    fclose(file);

    page_size = sysconf(_SC_PAGESIZE);
    if (page_size <= 0)
        page_size = 4096;
    return (uint32_t)(((uint64_t)rss_pages * (uint64_t)page_size) / (1024ull * 1024ull));
}

static uint64_t read_uint_file(const char *path)
{
    unsigned long long value = 0;
    FILE *file = fopen(path, "r");
    if (file) {
        if (fscanf(file, "%llu", &value) != 1)
            value = 0;
        fclose(file);
    }
    return value;
}

static uint32_t available_memory_mb(void)
{
    FILE *file = fopen("/proc/meminfo", "r");
    char line[256];
    unsigned long long kb = 0;
    if (!file)
        return 0;
    while (fgets(line, sizeof(line), file)) {
        if (sscanf(line, "MemAvailable: %llu kB", &kb) == 1)
            break;
    }
    fclose(file);
    return (uint32_t)(kb / 1024);
}

static bool read_number_file(const char *path, double *value)
{
    FILE *file = fopen(path, "r");

    if (!file)
        return false;
    if (fscanf(file, "%lf", value) != 1) {
        fclose(file);
        return false;
    }
    fclose(file);
    return true;
}

static const char *gpu_devfreq_name(const char *name)
{
    if (strcasestr(name, "gpu") || strcasestr(name, "mali") || strcasestr(name, "kgsl"))
        return name;
    return NULL;
}

/* Find a GPU devfreq entry under the common Linux/embedded locations. */
static bool gpu_devfreq_path(char *out, size_t out_size, const char *leaf)
{
    static const char *const roots[] = { "/sys/class/devfreq", "/sys/devices/platform" };
    DIR *dir;

    for (size_t r = 0; r < sizeof(roots) / sizeof(roots[0]); r++) {
        dir = opendir(roots[r]);
        if (!dir)
            continue;
        struct dirent *entry;
        while ((entry = readdir(dir))) {
            if (entry->d_name[0] == '.')
                continue;
            if (r == 0) {
                if (!gpu_devfreq_name(entry->d_name))
                    continue;
                snprintf(out, out_size, "%s/%s/%s", roots[r], entry->d_name, leaf);
                closedir(dir);
                return true;
            }
            if (!gpu_devfreq_name(entry->d_name))
                continue;
            char devdir[PATH_MAX];
            snprintf(devdir, sizeof(devdir), "%s/%s/devfreq", roots[r], entry->d_name);
            DIR *sub = opendir(devdir);
            if (!sub)
                continue;
            struct dirent *subentry;
            while ((subentry = readdir(sub))) {
                if (subentry->d_name[0] == '.')
                    continue;
                snprintf(out, out_size, "%s/%s/%s", devdir, subentry->d_name, leaf);
                closedir(sub);
                closedir(dir);
                return true;
            }
            closedir(sub);
        }
        closedir(dir);
    }

    dir = opendir("/sys/devices/platform/soc");
    if (dir) {
        struct dirent *entry;
        while ((entry = readdir(dir))) {
            if (!gpu_devfreq_name(entry->d_name))
                continue;
            char socdir[PATH_MAX];
            snprintf(socdir, sizeof(socdir), "/sys/devices/platform/soc/%s/devfreq",
                     entry->d_name);
            DIR *sub = opendir(socdir);
            if (!sub)
                continue;
            struct dirent *subentry;
            while ((subentry = readdir(sub))) {
                if (subentry->d_name[0] == '.')
                    continue;
                snprintf(out, out_size, "%s/%s/%s", socdir, subentry->d_name, leaf);
                closedir(sub);
                closedir(dir);
                return true;
            }
            closedir(sub);
        }
        closedir(dir);
    }
    return false;
}

static uint32_t gpu_clock_mhz(void)
{
    char path[PATH_MAX];
    double hz = 0;

    if (gpu_devfreq_path(path, sizeof(path), "cur_freq") &&
        read_number_file(path, &hz) && hz > 0)
        return (uint32_t)(hz / 1000000.0);
    static const char *const fallbacks[] = {
        "/sys/devices/platform/ff400000.gpu/devfreq/ff400000.gpu/cur_freq",
        "/sys/devices/platform/soc/1800000.gpu/devfreq/1800000.gpu/cur_freq",
        "/sys/kernel/debug/clk/clk_gpu/clk_rate",
        "/sys/kernel/debug/clk/gpu/clk_rate",
    };
    for (size_t i = 0; i < sizeof(fallbacks) / sizeof(fallbacks[0]); i++) {
        if (read_number_file(fallbacks[i], &hz) && hz > 0)
            return (uint32_t)(hz / 1000000.0);
    }
    return 0;
}

static int gpu_utilization_pct(void)
{
    static const char *const direct[] = {
        "/sys/kernel/debug/mali0/gpu_utilization",
        "/sys/kernel/debug/mali0/utilization",
        "/sys/kernel/debug/mali/gpu_utilization",
        "/sys/class/drm/card0/device/gpu_busy_percent",
        "/sys/devices/platform/ff400000.gpu/gpu_utilization",
        "/sys/devices/platform/ff400000.gpu/utilization",
    };
    double value = 0;
    char path[PATH_MAX];

    for (size_t i = 0; i < sizeof(direct) / sizeof(direct[0]); i++) {
        if (read_number_file(direct[i], &value) && value >= 0) {
            if (value > 100)
                value = 100;
            return (int)(value + 0.5);
        }
    }
    if (gpu_devfreq_path(path, sizeof(path), "load") &&
        read_number_file(path, &value) && value >= 0) {
        if (value > 100)
            value = 100;
        return (int)(value + 0.5);
    }
    return -1;
}

static uint32_t memory_used_pct(void)
{
    FILE *file = fopen("/proc/meminfo", "r");
    char line[256];
    unsigned long long total_kb = 0, available_kb = 0;

    if (!file)
        return 0;
    while (fgets(line, sizeof(line), file)) {
        if (sscanf(line, "MemTotal: %llu kB", &total_kb) == 1)
            continue;
        if (sscanf(line, "MemAvailable: %llu kB", &available_kb) == 1)
            continue;
    }
    fclose(file);
    if (!total_kb || available_kb > total_kb)
        return 0;
    return (uint32_t)(((total_kb - available_kb) * 100ull + total_kb / 2) / total_kb);
}

static int system_temp_c(void)
{
    DIR *dir = opendir("/sys/class/thermal");
    long max_milli = 0;

    if (dir) {
        struct dirent *entry;
        while ((entry = readdir(dir))) {
            if (strncmp(entry->d_name, "thermal_zone", 12) != 0)
                continue;
            char path[PATH_MAX];
            snprintf(path, sizeof(path), "/sys/class/thermal/%s/temp", entry->d_name);
            double value = 0;
            if (read_number_file(path, &value) && value > (double)max_milli)
                max_milli = (long)value;
        }
        closedir(dir);
    }
    if (max_milli <= 0) {
        dir = opendir("/sys/class/hwmon");
        if (dir) {
            struct dirent *entry;
            while ((entry = readdir(dir))) {
                if (entry->d_name[0] == '.')
                    continue;
                char path[PATH_MAX];
                snprintf(path, sizeof(path), "/sys/class/hwmon/%s/temp1_input", entry->d_name);
                double value = 0;
                if (read_number_file(path, &value) && value > (double)max_milli)
                    max_milli = (long)value;
            }
            closedir(dir);
        }
    }
    if (max_milli > 0)
        return (int)((max_milli + 500) / 1000);
    return -1;
}

#define OVERLAY_FRAME_HISTORY 240
static double g_frame_ms_history[OVERLAY_FRAME_HISTORY];
static unsigned int g_frame_ms_count;
static unsigned int g_frame_ms_pos;
static uint64_t g_frame_ms_last_ns;

static void frame_time_history_push(uint64_t now_ns)
{
    if (g_frame_ms_last_ns && now_ns > g_frame_ms_last_ns) {
        g_frame_ms_history[g_frame_ms_pos] =
            (double)(now_ns - g_frame_ms_last_ns) / 1000000.0;
        g_frame_ms_pos = (g_frame_ms_pos + 1) % OVERLAY_FRAME_HISTORY;
        if (g_frame_ms_count < OVERLAY_FRAME_HISTORY)
            g_frame_ms_count++;
    }
    g_frame_ms_last_ns = now_ns;
}

static double frame_time_p99_ms(void)
{
    double sorted[OVERLAY_FRAME_HISTORY];
    unsigned int n = g_frame_ms_count;

    if (!n)
        return 0.0;
    memcpy(sorted, g_frame_ms_history, (size_t)n * sizeof(sorted[0]));
    for (unsigned int i = 1; i < n; i++) {
        double value = sorted[i];
        unsigned int j = i;
        while (j > 0 && sorted[j - 1] > value) {
            sorted[j] = sorted[j - 1];
            j--;
        }
        sorted[j] = value;
    }
    unsigned int index = (unsigned int)(((unsigned long long)n * 99ull + 99ull) / 100ull);
    if (!index)
        index = 1;
    return sorted[index - 1];
}

static uint32_t memory_clock_mhz(void)
{
    DIR *dir = opendir("/sys/class/devfreq");
    uint64_t hz = 0;
    if (dir) {
        struct dirent *entry;
        while ((entry = readdir(dir))) {
            char path[512];
            if (!strcasestr(entry->d_name, "dmc") && !strcasestr(entry->d_name, "ddr") &&
                !strcasestr(entry->d_name, "dram"))
                continue;
            snprintf(path, sizeof(path), "/sys/class/devfreq/%s/cur_freq", entry->d_name);
            hz = read_uint_file(path);
            if (hz)
                break;
        }
        closedir(dir);
    }
    if (!hz)
        hz = read_uint_file("/sys/kernel/debug/clk/sclk_ddrc/clk_rate");
    return (uint32_t)(hz / 1000000ull);
}

static void finalize_overlay_sample(const FrameProfileSample *fp)
{
    SceGxmStats gxm_now;
    uint64_t total_lookups;

    memset(&gxm_now, 0, sizeof(gxm_now));
    SceGxm_get_stats(&gxm_now);

    g_pending_overlay.width = g_last_present_w > 0 ? g_last_present_w : (int)g_vita_conf_fb.width;
    g_pending_overlay.height =
        g_last_present_h > 0 ? g_last_present_h : (int)g_vita_conf_fb.height;
    g_pending_overlay.direct_present = g_last_present_direct;
    g_pending_overlay.scenes = fp->scenes;
    g_pending_overlay.gl_draws = (unsigned int)(gxm_now.gl_draws - g_sample_gxm_base.gl_draws);
    g_pending_overlay.vita_draws =
        (unsigned int)(gxm_now.vita_draws - g_sample_gxm_base.vita_draws);
    g_pending_overlay.vertices = (unsigned int)(gxm_now.vertices - g_sample_gxm_base.vertices);
    g_pending_overlay.tex_used_mb = (uint32_t)(gxm_now.tex_cache_bytes / (1024ull * 1024ull));
    g_pending_overlay.tex_budget_mb = (uint32_t)(gxm_now.tex_cache_budget / (1024ull * 1024ull));
    g_pending_overlay.tex_slots_used = gxm_now.tex_cache_slots_used;
    g_pending_overlay.tex_slots_total = gxm_now.tex_cache_slots_total;
    total_lookups = (uint64_t)gxm_now.tex_cache_hits + (uint64_t)gxm_now.tex_cache_misses;
    g_pending_overlay.tex_hit_pct =
        total_lookups > 0 ? (double)gxm_now.tex_cache_hits * 100.0 / (double)total_lookups : 0.0;
    g_pending_overlay.total_ms = fp->total_ms;
    g_pending_overlay.guest_ms = fp->guest_ms;
    g_pending_overlay.draw_ms = fp->draw_ms;
    g_pending_overlay.end_ms = fp->end_ms;
    g_pending_overlay.present_ms = fp->present_ms;
    g_pending_overlay.vblank_ms = fp->vblank_ms;

    fps_overlay_update(&g_pending_overlay);
}

static bool capture_active(void)
{
    if (!g_dump_initialised)
        (void)dump_requested();
    return g_dump_path != NULL || g_screenshot_requested != 0;
}

static void display_log_fps(void)
{
    static uint64_t last_ns;
    static uint64_t last_cpu_us;
    static unsigned int frames;
    static bool ready;
    static bool enabled;
    static bool overlay_enabled;
    static const char *metrics_path;
    struct timespec ts;
    uint64_t now;

    if (!ready) {
        enabled = vita2native_env_flag("VITA2NATIVE_DEBUG_FPS");
        overlay_enabled = fps_overlay_enabled();
        metrics_path = vita2native_env_str("VITA2NATIVE_DEBUG_METRICS_FILE");
        if (metrics_path && !metrics_path[0])
            metrics_path = NULL;
        ready = true;
    }
    if (!enabled && !overlay_enabled && !metrics_path)
        return;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    now = (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;

    if (!last_ns) {
        last_ns = now;
        if (overlay_enabled)
            last_cpu_us = process_cpu_us();
        g_frame_ms_last_ns = now;
        return;
    }

    if (overlay_enabled)
        frame_time_history_push(now);

    frames++;
    if (now - last_ns >= 1000000000ull) {
        const double elapsed = (double)(now - last_ns) / 1e9;
        const double fps = (double)frames / elapsed;
        unsigned int skipped = 0;
        unsigned int idle = 0;

        if (enabled || overlay_enabled) {
            skipped = frame_skip_take_skipped();
            idle = g_idle_presents;
            g_idle_presents = 0;
        }

        if (enabled) {
            if (skipped || idle)
                LOG("SceDisplay: %u frames in %.1f s (%.1f fps, %u skipped, %u idle)", frames,
                    elapsed, fps, skipped, idle);
            else
                LOG("SceDisplay: %u frames in %.1f s (%.1f fps)", frames, elapsed, fps);
        }

        if (vita2native_env_flag("VITA2NATIVE_DEBUG_CLOCK_TRACE")) {
            unsigned int total = g_time_trace_process + g_time_trace_rtc + g_time_trace_vcount;

            LOG("SceDisplay: clock reads with %u frames: process %u, rtc %u, vcount %u (%.1f "
                "per frame)",
                frames, g_time_trace_process, g_time_trace_rtc, g_time_trace_vcount,
                frames ? (double)total / (double)frames : 0.0);
            g_time_trace_process = 0;
            g_time_trace_rtc = 0;
            g_time_trace_vcount = 0;
        }

        if (overlay_enabled) {
            uint64_t cpu_us = process_cpu_us();
            double cpu_pct =
                elapsed > 0.0 ? (double)(cpu_us - last_cpu_us) * 100.0 / (elapsed * 1e6) : 0.0;

            last_cpu_us = cpu_us;
            memset(&g_pending_overlay, 0, sizeof(g_pending_overlay));
            g_pending_overlay.fps = fps;
            g_pending_overlay.cpu_pct = cpu_pct;
            g_pending_overlay.rss_mb = process_rss_mb();
            g_pending_overlay.available_mb = available_memory_mb();
            g_pending_overlay.cpu_mhz = (uint32_t)(read_uint_file(
                "/sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq") / 1000ull);
            g_pending_overlay.gpu_pct = gpu_utilization_pct();
            g_pending_overlay.gpu_mhz = gpu_clock_mhz();
            g_pending_overlay.memory_pct = memory_used_pct();
            g_pending_overlay.memory_mhz = memory_clock_mhz();
            g_pending_overlay.temp_c = system_temp_c();
            g_pending_overlay.p99_ms = frame_time_p99_ms();
            g_pending_overlay.skipped = skipped;
            g_pending_overlay.idle = idle;
            SceGxm_get_stats(&g_sample_gxm_base);
            g_overlay_sample_pending = true;
            frame_profile_begin_sample(now);
        }

        if (metrics_path) {
            FILE *file = fopen(metrics_path, "a");

            if (file) {
                fprintf(file, "%llu,%.3f,%u\n", (unsigned long long)(now / 1000000ull), fps,
                        g_frame_count);
                fclose(file);
            }
        }

        last_ns = now;
        frames = 0;
    }
}

EXPORT(SceDisplayUser, 0x7A410B64, int, sceDisplaySetFrameBuf, const SceDisplayFrameBuf *pParam,
       SceDisplaySetBufSync sync)
{
    uint64_t present_started = frame_profile_active() ? frame_profile_now_ns() : 0;
    bool frame_skipped;

    /* A frame that is being captured has to be a real one. */
    frame_skip_hold_next(capture_active());
    frame_skipped = !frame_skip_frame_current();

    (void)sync;

    if (pParam)
        g_vita_conf_fb = *pParam;

    if (pParam && !frame_skipped) {
        unsigned int present_texture;
        int present_width, present_height;
        HostVideo *video = display_video();
        unsigned int damage = SceGxm_take_frame_damage();
        bool presented = false;
        bool unchanged = false;

        if (video) {
            const V2NOverlayMode overlay_mode = v2n_overlay_mode();
            const uint32_t *image = NULL;
            int overlay_width = 0, overlay_height = 0;
            unsigned int overlay_serial = 0;

            if (overlay_mode == V2N_OVERLAY_STATS) {
                image = fps_overlay_image(&overlay_width, &overlay_height);
                if (image)
                    overlay_serial = fps_overlay_image_serial();
            } else if (overlay_mode == V2N_OVERLAY_MODERN) {
                image = v2n_overlay_modern_image(&overlay_width, &overlay_height);
                if (image)
                    overlay_serial = 1;
            }
            host_video_set_overlay(video, image, overlay_width, overlay_height, overlay_serial);
        }

        if (video &&
            SceGxm_get_present_frame(pParam->base, &present_texture, &present_width,
                                     &present_height)) {
            /*
             * Nothing was drawn since the last present and it is the same surface,
             * so the screen already shows this frame and the blit would cost the
             * same as a real one. A capture still needs it, and every tenth frame
             * is presented anyway in case the guest wrote the buffer in a way that
             * is not counted as damage.
             */
            unchanged = g_present_valid && present_texture == g_present_texture && damage == 0 &&
                        g_present_age < 10 && !capture_active();
            if (unchanged)
                g_idle_presents++;

            if (!unchanged) {
                presented = host_video_present_texture(video, present_texture, present_width,
                                                       present_height);
                if (presented) {
                    g_present_texture = present_texture;
                    g_present_valid = true;
                    g_present_age = 0;
                    g_last_present_w = present_width;
                    g_last_present_h = present_height;
                    g_last_present_direct = true;
                } else {
                    g_present_valid = false;
                }
            }
        }

        g_present_age++;

        if (!presented && !unchanged) {
            CommonDialogOverlay overlay;

            if (SceCommonDialog_getOverlay(&overlay)) {
                CommonDialogOverlay_render(&overlay, (uint32_t *)pParam->base, (int)pParam->width,
                                           (int)pParam->height, (int)pParam->pitch);
                SceCommonDialog_overlayPresented();
            }
            if (!video)
                fps_overlay_render((uint32_t *)pParam->base, (int)pParam->width,
                                   (int)pParam->height, (int)pParam->pitch);
            dump_framebuffer(pParam);

            if (video && pParam->base && pParam->width && pParam->height) {
                host_video_present(video, pParam->base, (int)pParam->width, (int)pParam->height,
                                   (int)pParam->pitch);
                g_last_present_w = (int)pParam->width;
                g_last_present_h = (int)pParam->height;
                g_last_present_direct = false;
            }
        } else if (dump_requested()) {
            dump_present_texture(present_width, present_height);
        }

        /*
         * A SIGUSR2 request is serviced here, on the thread that presents: the
         * frame is complete, the GL context is current, and file I/O is allowed.
         * The presented texture is the authoritative image, so it is preferred
         * over the guest buffer.
         */
        if (g_screenshot_requested &&
            (presented || (g_capture_frame_valid && g_capture_frame == g_frame_count))) {
            char file_path[128];
            bool written;

            snprintf(file_path, sizeof(file_path), "screenshot-%04u.bmp", g_frame_count);
            written = presented ? write_texture_bmp(file_path, present_width, present_height)
                                : write_guest_bmp(file_path, pParam);
            g_screenshot_requested = 0;
            g_capture_frame_valid = false;

            if (written)
                LOG("SceDisplay: screenshot %u written to %s", g_frame_count, file_path);
            else
                LOG("SceDisplay: screenshot %u could not be written to %s", g_frame_count,
                    file_path);
        }
    }
    if (present_started) {
        uint64_t now = frame_profile_now_ns();

        frame_profile_present(now - present_started, now);
        if (g_overlay_sample_pending) {
            FrameProfileSample fp_sample;

            if (frame_profile_take_sample(&fp_sample)) {
                finalize_overlay_sample(&fp_sample);
                g_overlay_sample_pending = false;
            }
        }
    }

    frame_skip_frame_end(frame_skipped);

    g_frame_count++;
    display_log_fps();

    return 0;
}

EXPORT(SceDisplayUser, 0x42AE6BBC, int, sceDisplayGetFrameBuf, SceDisplayFrameBuf *pParam,
       SceDisplaySetBufSync sync)
{
    (void)sync;

    if (pParam)
        *pParam = g_vita_conf_fb;

    return 0;
}

static void vblank_wait(unsigned int periods)
{
    uint64_t started;
    uint64_t now;
    uint64_t deadline;
    struct timespec ts;
    int ret;

    if (!periods)
        return;

    started = frame_profile_active() ? frame_profile_now_ns() : 0;
    now = host_monotonic_ns();

    /* First boundary strictly after now, then `periods` boundaries in all. */
    deadline = g_vblank_epoch_ns +
               ((now - g_vblank_epoch_ns) / VBLANK_PERIOD_NS + periods) * VBLANK_PERIOD_NS;

    ts.tv_sec = (time_t)(deadline / 1000000000ull);
    ts.tv_nsec = (long)(deadline % 1000000000ull);
    do {
        ret = clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL);
    } while (ret == EINTR);

    if (started)
        frame_profile_add_vblank_wait(frame_profile_now_ns() - started);
}

EXPORT(SceDisplay, 0x5795E898, int, sceDisplayWaitVblankStart, void)
{
    vblank_wait(1);
    return 0;
}

EXPORT(SceDisplay, 0xF51523CB, int, _sceDisplaySetFrameBuf, const SceDisplayFrameBuf *pParam,
       SceDisplaySetBufSync sync)
{
    return sceDisplaySetFrameBuf(pParam, sync);
}

EXPORT(SceDisplay, 0xA753B0CA, int, _sceDisplayGetFrameBuf, SceDisplayFrameBuf *pParam,
       SceDisplaySetBufSync sync)
{
    return sceDisplayGetFrameBuf(pParam, sync);
}

EXPORT(SceDisplay, 0x7178FADA, int, sceDisplayGetPrimaryHead, void)
{
    return 0;
}

EXPORT(SceDisplay, 0xA08CA60D, int, sceDisplayGetRefreshRate, float *pFps)
{
    if (!pFps)
        return -1;
    *pFps = 60.0f;
    return 0;
}

EXPORT(SceDisplay, 0x2EBFC7CB, int, sceDisplayGetMaximumFrameBufResolution, int *width,
       int *height)
{
    if (width)
        *width = 960;
    if (height)
        *height = 544;
    return 0;
}

unsigned int g_time_trace_vcount;

EXPORT(SceDisplay, 0xB6FDE0BA, int, sceDisplayGetVcount, void)
{
    uint64_t now = host_monotonic_ns();

    g_time_trace_vcount++;
    uint64_t index =
        now > g_vblank_epoch_ns ? (now - g_vblank_epoch_ns) / VBLANK_PERIOD_NS : 0;

    return (int)(index & 0x7fffffffu);
}

static int display_wait_vblanks(unsigned int count)
{
    vblank_wait(count);
    return 0;
}

EXPORT(SceDisplay, 0x78B41B92, int, sceDisplayWaitVblankStartCB, void)
{
    return display_wait_vblanks(1);
}

EXPORT(SceDisplay, 0xDD0A13B8, int, sceDisplayWaitVblankStartMulti, unsigned int vcount)
{
    return display_wait_vblanks(vcount);
}

EXPORT(SceDisplay, 0x05F27764, int, sceDisplayWaitVblankStartMultiCB, unsigned int vcount)
{
    return display_wait_vblanks(vcount);
}

EXPORT(SceDisplay, 0x9423560C, int, sceDisplayWaitSetFrameBuf, void)
{
    return display_wait_vblanks(1);
}

EXPORT(SceDisplay, 0x814C90AF, int, sceDisplayWaitSetFrameBufCB, void)
{
    return display_wait_vblanks(1);
}

EXPORT(SceDisplay, 0x7D9864A8, int, sceDisplayWaitSetFrameBufMulti, unsigned int vcount)
{
    return display_wait_vblanks(vcount);
}

EXPORT(SceDisplay, 0x3E796EF5, int, sceDisplayWaitSetFrameBufMultiCB, unsigned int vcount)
{
    return display_wait_vblanks(vcount);
}

EXPORT(SceDisplay, 0x6BDF4C4D, int, sceDisplayRegisterVblankStartCallback, SceUID uid)
{
    (void)uid;
    return 0;
}

EXPORT(SceDisplay, 0x98436A80, int, sceDisplayUnregisterVblankStartCallback, SceUID uid)
{
    (void)uid;
    return 0;
}

EXPORT(SceDisplay, 0x9686859E, int, sceDisplayGetVcountInternal, int display)
{
    (void)display;

    return sceDisplayGetVcount();
}

/* Internal/compat aliases used by the shell and media applications. */
EXPORT(SceDisplayUser, 0x89F86A1E, int, sceDisplaySetFrameBufInternal, int buffer_index, int unk,
       const SceDisplayFrameBuf *pParam, SceDisplaySetBufSync sync)
{
    (void)unk;
    if (buffer_index != 0)
        return 0;
    return sceDisplaySetFrameBuf(pParam, sync);
}

EXPORT(SceDisplay, 0x7A8CB78E, int, _sceDisplaySetFrameBufInternal, int buffer_index, int unk,
       const SceDisplayFrameBuf *pParam, SceDisplaySetBufSync sync)
{
    (void)unk;
    if (buffer_index != 0)
        return 0;
    return sceDisplaySetFrameBuf(pParam, sync);
}

EXPORT(SceDisplayUser, 0x8C36B628, int, sceDisplaySetFrameBufForCompat,
       const SceDisplayFrameBuf *pParam, SceDisplaySetBufSync sync)
{
    return sceDisplaySetFrameBuf(pParam, sync);
}

EXPORT(SceDisplay, 0x45BCB941, int, _sceDisplaySetFrameBufForCompat,
       const SceDisplayFrameBuf *pParam, SceDisplaySetBufSync sync)
{
    return sceDisplaySetFrameBuf(pParam, sync);
}

EXPORT(SceDisplayUser, 0x5213F74B, int, sceDisplayGetFrameBufInternal, SceDisplayFrameBuf *pParam,
       SceDisplaySetBufSync sync)
{
    return sceDisplayGetFrameBuf(pParam, sync);
}

EXPORT(SceDisplay, 0x86A8E436, int, _sceDisplayGetFrameBufInternal, SceDisplayFrameBuf *pParam,
       SceDisplaySetBufSync sync)
{
    return sceDisplayGetFrameBuf(pParam, sync);
}

static int display_get_maximum_resolution(int *width, int *height)
{
    return sceDisplayGetMaximumFrameBufResolution(width, height);
}

EXPORT_FUNC(SceDisplayUser, 0x8848ADDD, display_get_maximum_resolution)

EXPORT(SceDisplayUser, 0x0BFB78C6, int, sceDisplayGetResolutionInfoInternal, void *info)
{
    (void)info;
    return 0;
}

EXPORT(SceDisplay, 0xFEFEB240, int, _sceDisplayGetResolutionInfoInternal, void *info)
{
    (void)info;
    return 0;
}

DECLARE_LIBRARY(SceDisplay, 0x5ed8f994);
DECLARE_LIBRARY(SceDisplayUser, 0x4faacd11);

void SceDisplay_get_window_size(int *width, int *height)
{
    if (width)
        *width = 960;
    if (height)
        *height = 544;
}

int SceDisplay_init(HostGpuDevice device)
{
    (void)device;

    /* The vblank grid starts before any guest thread can wait on it. */
    g_vblank_epoch_ns = host_monotonic_ns();

    /* Bring SDL up before guest threads start rendering. SDL's X11/GLX
       initialisation and the guest's llvmpipe shader JIT both touch LLVM, and
       letting them run concurrently crashes in llvmpipe's MCJIT. */
    display_video();
    return 0;
}

int SceDisplay_finish(void)
{
    return 0;
}
