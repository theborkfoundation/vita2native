#ifndef VITA2NATIVE_FRAME_PROFILE_H
#define VITA2NATIVE_FRAME_PROFILE_H

#include <stdbool.h>
#include <stdint.h>

/*
 * Whole-frame timing, enabled with VITA2NATIVE_DEBUG_PROFILE_FRAME=1 or
 * triggered for a single sampled frame once a second by the stats overlay.
 *
 * VITA2NATIVE_DEBUG_PROFILE covers GXM internals only, which is not enough to tell
 * where a slow title spends its frame: on the handhelds most of it is guest
 * code and vblank waits. These counters split the interval between presented
 * frames into the GXM draw/end work, the presentation, vblank sleeps, and the
 * remainder (guest execution).
 *
 * All calls are cheap no-ops while neither continuous profiling nor a 1s
 * sample is active.
 */
typedef struct {
    double total_ms;
    double guest_ms;
    double draw_ms;
    double end_ms;
    double present_ms;
    double vblank_ms;
    unsigned int scenes;
    unsigned int vblank_calls;
} FrameProfileSample;

bool frame_profile_enabled(void);
bool frame_profile_active(void);

uint64_t frame_profile_now_ns(void);

void frame_profile_add_draw(uint64_t ns);
void frame_profile_add_scene(uint64_t ns);
void frame_profile_add_vblank_wait(uint64_t ns);
void frame_profile_add_flip_wait(uint64_t ns);

/* Arm a single-frame timing capture starting at `now_ns`. */
void frame_profile_begin_sample(uint64_t now_ns);
bool frame_profile_sample_armed(void);

/* Returns true once when a single-frame sample finishes on frame_profile_present(). */
bool frame_profile_take_sample(FrameProfileSample *out);

/* Call once per presentation; logs an averaged summary every two seconds when
   VITA2NATIVE_DEBUG_PROFILE_FRAME=1 and completes any armed single-frame sample. */
void frame_profile_present(uint64_t present_ns, uint64_t now_ns);

#endif
