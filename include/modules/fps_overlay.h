#ifndef VITA2NATIVE_FPS_OVERLAY_H
#define VITA2NATIVE_FPS_OVERLAY_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    double fps;
    double cpu_pct;
    uint32_t rss_mb;
    uint32_t available_mb;
    uint32_t cpu_mhz;
    uint32_t memory_mhz;
    int gpu_pct; /* -1 when the GPU load is unavailable */
    uint32_t gpu_mhz;
    uint32_t memory_pct; /* system RAM used, percent */
    int temp_c; /* -1 when no thermal sensor is readable */
    double p99_ms; /* 99th percentile frame interval */
    int width;
    int height;
    bool direct_present;
    unsigned int skipped;
    unsigned int idle;
    unsigned int scenes;
    unsigned int gl_draws;
    unsigned int vita_draws;
    unsigned int vertices;
    uint32_t tex_used_mb;
    uint32_t tex_budget_mb;
    uint32_t tex_slots_used;
    uint32_t tex_slots_total;
    double tex_hit_pct;
    double total_ms;
    double guest_ms;
    double draw_ms;
    double end_ms;
    double present_ms;
    double vblank_ms;
} StatsOverlaySample;

/* Enabled with VITA2NATIVE_VIDEO_OVERLAY=stats. */
bool fps_overlay_enabled(void);

/* Updates the stats pane; SceDisplay calls this once per second. */
void fps_overlay_update(const StatsOverlaySample *sample);

/*
 * Draws the stats pane into an A8B8G8R8 framebuffer. `pitch` is in pixels.
 * The renderer clips to the framebuffer and only touches the pane area.
 */
void fps_overlay_render(uint32_t *pixels, int width, int height, int pitch);

/*
 * Returns the bottom stats banner as an opaque, top-down RGBA image for the
 * presenter. Returns NULL when the overlay is disabled.
 */
const uint32_t *fps_overlay_image(int *width, int *height);

/* Increments whenever fps_overlay_image() redraws the banner. Lets the
   presenter skip re-uploading an unchanged overlay texture. */
unsigned int fps_overlay_image_serial(void);

#endif
