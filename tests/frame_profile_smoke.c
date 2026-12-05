#include "frame_profile.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "test.h"

#define THREADS 4
#define UPDATES 2000

static atomic_bool stress_start;

static void *record_sample(void *unused)
{
    (void)unused;
    for (int i = 0; i < UPDATES; i++) {
        frame_profile_add_draw(1000);
        frame_profile_add_scene(2000);
        frame_profile_add_vblank_wait(3000);
    }
    return NULL;
}

static void *record_during_transitions(void *unused)
{
    (void)unused;
    while (!atomic_load(&stress_start)) {
    }
    for (int i = 0; i < 50000; i++) {
        frame_profile_add_draw(1000);
        frame_profile_add_scene(2000);
        frame_profile_add_vblank_wait(3000);
    }
    return NULL;
}

int main(void)
{
    pthread_t threads[THREADS];
    FrameProfileSample sample;
    const uint64_t start = 1000000000ull;

    frame_profile_begin_sample(start);
    for (int i = 0; i < THREADS; i++)
        REQUIRE(pthread_create(&threads[i], NULL, record_sample, NULL) == 0);
    for (int i = 0; i < THREADS; i++)
        REQUIRE(pthread_join(threads[i], NULL) == 0);
    frame_profile_present(4000000, start + 1000000000ull);
    REQUIRE(frame_profile_take_sample(&sample));
    REQUIRE(!frame_profile_take_sample(NULL));
    REQUIRE(sample.scenes == THREADS * UPDATES);
    REQUIRE(sample.vblank_calls == THREADS * UPDATES);
    REQUIRE(sample.draw_ms == 8.0 && sample.end_ms == 16.0);
    REQUIRE(sample.vblank_ms == 24.0 && sample.present_ms == 4.0);
    REQUIRE(sample.total_ms == 1000.0 && sample.guest_ms == 948.0);

    /* Draw and vblank threads can cross sample start/end on another thread. */
    for (int i = 0; i < THREADS; i++)
        REQUIRE(pthread_create(&threads[i], NULL, record_during_transitions, NULL) == 0);
    atomic_store(&stress_start, true);
    for (int i = 0; i < 4000; i++) {
        frame_profile_begin_sample(start);
        frame_profile_present(0, start + 1000000000ull);
        REQUIRE(frame_profile_take_sample(&sample));
    }
    for (int i = 0; i < THREADS; i++)
        REQUIRE(pthread_join(threads[i], NULL) == 0);
    puts("frame_profile_smoke: ok");
    return 0;
}
