#include <stdatomic.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include "frame_profile.h"
#include "settings.h"

static pthread_once_t g_enabled_once = PTHREAD_ONCE_INIT;
static bool g_enabled;

static uint64_t g_last_present_ns;
static uint64_t g_last_log_ns;
static uint64_t g_interval_ns;
static uint64_t g_present_ns;
static uint64_t g_flip_ns;
static uint64_t g_vblank_ns;
static uint64_t g_draw_ns;
static uint64_t g_scene_ns;
static unsigned int g_frames;
static unsigned int g_vblank_calls;
static unsigned int g_scenes;

/* Single-frame sample accumulators used by the 1 Hz stats overlay. */
static atomic_bool g_sample_armed;
static pthread_mutex_t g_sample_lock = PTHREAD_MUTEX_INITIALIZER;
static bool g_sample_ready;
static uint64_t g_sample_start_ns;
static uint64_t g_sample_vblank_ns;
static uint64_t g_sample_draw_ns;
static uint64_t g_sample_scene_ns;
static unsigned int g_sample_vblank_calls;
static unsigned int g_sample_scenes;
static FrameProfileSample g_sample_result;

static void frame_profile_init_enabled(void)
{
    g_enabled = vita2native_env_flag("VITA2NATIVE_DEBUG_PROFILE_FRAME");
}

bool frame_profile_enabled(void)
{
    pthread_once(&g_enabled_once, frame_profile_init_enabled);
    return g_enabled;
}

bool frame_profile_sample_armed(void)
{
    return atomic_load_explicit(&g_sample_armed, memory_order_relaxed);
}

bool frame_profile_active(void)
{
    return frame_profile_enabled() || frame_profile_sample_armed();
}

uint64_t frame_profile_now_ns(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

/* Draws and scenes may be recorded from different guest threads than the one
   presenting, so use the 64-bit atomic helpers even though this is only a
   diagnostic. */
static void add_u64(uint64_t *value, uint64_t amount)
{
    __sync_fetch_and_add(value, amount);
}

void frame_profile_begin_sample(uint64_t now_ns)
{
    pthread_mutex_lock(&g_sample_lock);
    g_sample_vblank_ns = 0;
    g_sample_draw_ns = 0;
    g_sample_scene_ns = 0;
    g_sample_vblank_calls = 0;
    g_sample_scenes = 0;
    g_sample_start_ns = now_ns;
    g_sample_ready = false;
    atomic_store_explicit(&g_sample_armed, true, memory_order_release);
    pthread_mutex_unlock(&g_sample_lock);
}

bool frame_profile_take_sample(FrameProfileSample *out)
{
    bool ready;

    pthread_mutex_lock(&g_sample_lock);
    ready = g_sample_ready;
    if (ready) {
        if (out)
            *out = g_sample_result;
        g_sample_ready = false;
    }
    pthread_mutex_unlock(&g_sample_lock);
    return ready;
}

void frame_profile_add_draw(uint64_t ns)
{
    if (frame_profile_enabled())
        add_u64(&g_draw_ns, ns);
    if (frame_profile_sample_armed()) {
        pthread_mutex_lock(&g_sample_lock);
        if (frame_profile_sample_armed())
            g_sample_draw_ns += ns;
        pthread_mutex_unlock(&g_sample_lock);
    }
}

void frame_profile_add_scene(uint64_t ns)
{
    if (frame_profile_enabled()) {
        add_u64(&g_scene_ns, ns);
        __sync_fetch_and_add(&g_scenes, 1);
    }
    if (frame_profile_sample_armed()) {
        pthread_mutex_lock(&g_sample_lock);
        if (frame_profile_sample_armed()) {
            g_sample_scene_ns += ns;
            g_sample_scenes++;
        }
        pthread_mutex_unlock(&g_sample_lock);
    }
}

void frame_profile_add_vblank_wait(uint64_t ns)
{
    if (frame_profile_enabled()) {
        add_u64(&g_vblank_ns, ns);
        __sync_fetch_and_add(&g_vblank_calls, 1);
    }
    if (frame_profile_sample_armed()) {
        pthread_mutex_lock(&g_sample_lock);
        if (frame_profile_sample_armed()) {
            g_sample_vblank_ns += ns;
            g_sample_vblank_calls++;
        }
        pthread_mutex_unlock(&g_sample_lock);
    }
}

void frame_profile_add_flip_wait(uint64_t ns)
{
    if (frame_profile_enabled())
        add_u64(&g_flip_ns, ns);
}

void frame_profile_present(uint64_t present_ns, uint64_t now_ns)
{
    uint64_t interval;
    double frames;

    if (frame_profile_sample_armed()) {
        pthread_mutex_lock(&g_sample_lock);
        if (frame_profile_sample_armed()) {
            double total_ms =
                now_ns > g_sample_start_ns ? (double)(now_ns - g_sample_start_ns) / 1e6 : 0.0;
            double draw_ms = (double)g_sample_draw_ns / 1e6;
            double end_ms = (double)g_sample_scene_ns / 1e6;
            double pres_ms = (double)present_ns / 1e6;
            double vblank_ms = (double)g_sample_vblank_ns / 1e6;
            double guest_ms = total_ms - draw_ms - end_ms - pres_ms - vblank_ms;

            if (guest_ms < 0.0)
                guest_ms = 0.0;

            g_sample_result.total_ms = total_ms;
            g_sample_result.guest_ms = guest_ms;
            g_sample_result.draw_ms = draw_ms;
            g_sample_result.end_ms = end_ms;
            g_sample_result.present_ms = pres_ms;
            g_sample_result.vblank_ms = vblank_ms;
            g_sample_result.scenes = g_sample_scenes;
            g_sample_result.vblank_calls = g_sample_vblank_calls;
            g_sample_ready = true;
            atomic_store_explicit(&g_sample_armed, false, memory_order_release);
        }
        pthread_mutex_unlock(&g_sample_lock);
    }

    if (!frame_profile_enabled())
        return;

    if (!g_last_present_ns) {
        g_last_present_ns = now_ns;
        g_last_log_ns = now_ns;
        return;
    }

    interval = now_ns - g_last_present_ns;
    g_last_present_ns = now_ns;
    add_u64(&g_interval_ns, interval);
    add_u64(&g_present_ns, present_ns);
    __sync_fetch_and_add(&g_frames, 1);

    if (now_ns - g_last_log_ns < 2000000000ull)
        return;

    frames = (double)g_frames;
    if (frames > 0.0) {
        double average = (double)g_interval_ns / frames;
        double present = (double)g_present_ns / frames;
        double flip = (double)g_flip_ns / frames;
        double vblank = (double)g_vblank_ns / frames;
        double draw = (double)g_draw_ns / frames;
        double scene = (double)g_scene_ns / frames;
        double guest = average - present - vblank - draw - scene;

        if (guest < 0.0)
            guest = 0.0;

        fprintf(stderr,
                "SceDisplay: frame %.1f ms (%.1f fps): present %.1f (flip %.1f), "
                "vblank %.1f ms (%.1f waits), gxm draw %.1f + end %.1f (%.1f scenes), "
                "guest %.1f ms\n",
                average / 1e6, average > 0.0 ? 1e9 / average : 0.0, present / 1e6, flip / 1e6,
                vblank / 1e6, frames > 0.0 ? (double)g_vblank_calls / frames : 0.0, draw / 1e6,
                scene / 1e6, frames > 0.0 ? (double)g_scenes / frames : 0.0, guest / 1e6);
    }

    g_interval_ns = 0;
    g_present_ns = 0;
    g_flip_ns = 0;
    g_vblank_ns = 0;
    g_draw_ns = 0;
    g_scene_ns = 0;
    g_frames = 0;
    g_vblank_calls = 0;
    g_scenes = 0;
    g_last_log_ns = now_ns;
}
