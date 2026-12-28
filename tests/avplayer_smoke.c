/*
 * SceAvPlayer test: real MP4 decode through static FFmpeg, file callbacks,
 * memory callbacks, NV12 video, S16 audio and playback controls.
 */
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <psp2/avplayer.h>
#include "fs.h"
#include "test.h"

const void *module_get_func_export(uint32_t lib_nid, uint32_t func_nid, void *importer);

int sceAvPlayerPostInit(SceAvPlayerHandle handle);
int sceAvPlayerStreamCount(SceAvPlayerHandle handle);
int sceAvPlayerEnableStream(SceAvPlayerHandle handle, uint32_t stream_no);
int sceAvPlayerDisableStream(SceAvPlayerHandle handle, uint32_t stream_no);

static const char *g_fixture_path;
static FILE *g_file;
static int g_alloc_count, g_free_count, g_tex_alloc_count, g_tex_free_count;
static int g_events[32];
static int g_event_count;

static void *test_alloc(void *arg, uint32_t alignment, uint32_t size)
{
    void *ptr;

    (void)arg;
    (void)alignment;
    ptr = malloc(size);
    if (ptr)
        g_alloc_count++;
    return ptr;
}

static void test_free(void *arg, void *ptr)
{
    (void)arg;
    if (ptr) {
        g_free_count++;
        free(ptr);
    }
}

static void *test_alloc_tex(void *arg, uint32_t alignment, uint32_t size)
{
    void *ptr;

    (void)arg;
    (void)alignment;
    ptr = malloc(size);
    if (ptr)
        g_tex_alloc_count++;
    return ptr;
}

static void test_free_tex(void *arg, void *ptr)
{
    (void)arg;
    if (ptr) {
        g_tex_free_count++;
        free(ptr);
    }
}

static int cb_open(void *p, const char *filename)
{
    (void)p;
    (void)filename;
    g_file = fopen(g_fixture_path, "rb");
    return g_file ? 0 : -1;
}

static int cb_close(void *p)
{
    (void)p;
    if (g_file) {
        fclose(g_file);
        g_file = NULL;
    }
    return 0;
}

static uint64_t cb_size(void *p)
{
    long size;

    (void)p;
    if (!g_file)
        return 0;
    fseek(g_file, 0, SEEK_END);
    size = ftell(g_file);
    return size > 0 ? (uint64_t)size : 0;
}

static int cb_read(void *p, uint8_t *buffer, uint64_t position, uint32_t length)
{
    size_t got;

    (void)p;
    if (!g_file)
        return -1;
    if (fseek(g_file, (long)position, SEEK_SET) != 0)
        return -1;
    got = fread(buffer, 1, length, g_file);
    return (int)got;
}

static void cb_event(void *p, int32_t event_id, int32_t source_id, void *event_data)
{
    (void)p;
    (void)source_id;
    (void)event_data;
    if (g_event_count < (int)(sizeof(g_events) / sizeof(g_events[0])))
        g_events[g_event_count++] = event_id;
}

static int check_export(uint32_t lib_nid, uint32_t func_nid, const char *what)
{
    if (module_get_func_export(lib_nid, func_nid, NULL))
        return 0;
    fprintf(stderr, "%s (0x%08x/0x%08x) is not in the export table\n", what, lib_nid, func_nid);
    return 1;
}

static bool event_seen(int event_id)
{
    for (int i = 0; i < g_event_count; i++) {
        if (g_events[i] == event_id)
            return true;
    }
    return false;
}

static bool wait_video(SceAvPlayerHandle player, SceAvPlayerFrameInfo *frame, uint64_t min_ts,
                       int timeout_ms)
{
    for (int waited = 0; waited < timeout_ms; waited++) {
        memset(frame, 0, sizeof(*frame));
        if (sceAvPlayerGetVideoData(player, frame) == SCE_TRUE && frame->timeStamp >= min_ts)
            return true;
        usleep(5000);
    }
    return false;
}

static bool wait_audio(SceAvPlayerHandle player, SceAvPlayerFrameInfo *frame, int timeout_ms)
{
    for (int waited = 0; waited < timeout_ms; waited++) {
        memset(frame, 0, sizeof(*frame));
        if (sceAvPlayerGetAudioData(player, frame) == SCE_TRUE)
            return true;
        usleep(5000);
    }
    return false;
}

static int test_callbacks(void)
{
    SceAvPlayerInitData init_data;
    SceAvPlayerStreamInfo stream;
    SceAvPlayerFrameInfo frame, second;
    SceAvPlayerHandle player;
    const char *first_data;

    memset(&init_data, 0, sizeof(init_data));
    init_data.memoryReplacement.allocate = test_alloc;
    init_data.memoryReplacement.deallocate = test_free;
    init_data.memoryReplacement.allocateTexture = test_alloc_tex;
    init_data.memoryReplacement.deallocateTexture = test_free_tex;
    init_data.fileReplacement.open = cb_open;
    init_data.fileReplacement.close = cb_close;
    init_data.fileReplacement.readOffset = cb_read;
    init_data.fileReplacement.size = cb_size;
    init_data.eventReplacement.eventCallback = cb_event;
    init_data.numOutputVideoFrameBuffers = 3;

    player = sceAvPlayerInit(&init_data);
    CHECK(player >= 0, "init failed (%d)", player);
    if (player < 0)
        return 1;

    CHECK(sceAvPlayerPostInit(player) == 0, "post init failed");
    CHECK(sceAvPlayerAddSource(player, "embedded.mp4") == 0, "add source failed");
    CHECK(g_event_count >= 2 && g_events[0] == 5 && g_events[1] == 2,
          "add source events %d/%d", g_event_count > 0 ? g_events[0] : -1,
          g_event_count > 1 ? g_events[1] : -1);
    CHECK(sceAvPlayerStreamCount(player) == 2, "unexpected stream count");

    memset(&stream, 0, sizeof(stream));
    CHECK(sceAvPlayerGetStreamInfo(player, 0, &stream) == 0, "video stream info failed");
    CHECK(stream.type == SCE_AVPLAYER_VIDEO && stream.details.video.width == 160 &&
              stream.details.video.height == 96,
          "video stream is %ux%u type %u", stream.details.video.width, stream.details.video.height,
          stream.type);
    CHECK(stream.duration >= 1900 && stream.duration <= 2100, "video duration %llu",
          (unsigned long long)stream.duration);
    memset(&stream, 0, sizeof(stream));
    CHECK(sceAvPlayerGetStreamInfo(player, 1, &stream) == 0, "audio stream info failed");
    CHECK(stream.type == SCE_AVPLAYER_AUDIO && stream.details.audio.channelCount == 2 &&
              stream.details.audio.sampleRate == 48000 && stream.details.audio.size > 0,
          "audio stream info failed");

    memset(&frame, 0, sizeof(frame));
    CHECK(sceAvPlayerGetVideoData(player, &frame) == SCE_FALSE, "video before start");
    CHECK(sceAvPlayerStart(player) == 0, "start failed");
    CHECK(event_seen(3), "play event missing");
    CHECK(sceAvPlayerIsActive(player) == SCE_TRUE, "player not active after start");

    CHECK(wait_video(player, &frame, 0, 300), "no first video frame");
    CHECK(frame.pData != NULL && frame.details.video.width == 160 &&
              frame.details.video.height == 96,
          "first video frame is empty");
    first_data = (const char *)frame.pData;
    if (frame.pData) {
        uint32_t y_size = 160 * 96;
        uint32_t non_black = 0;
        uint32_t chroma_non_grey = 0;

        for (uint32_t i = 0; i < y_size; i++)
            non_black += frame.pData[i] != 0 && frame.pData[i] != 16;
        for (uint32_t i = y_size; i < y_size + y_size / 2; i += 2)
            chroma_non_grey += frame.pData[i] != 128 || frame.pData[i + 1] != 128;
        CHECK(non_black > 1000, "video frame is nearly black (%u)", non_black);
        CHECK(chroma_non_grey > 100, "video chroma is flat (%u)", chroma_non_grey);
    }

    CHECK(wait_video(player, &second, frame.timeStamp + 1, 500), "no second video frame");
    CHECK(second.pData != NULL && (const void *)second.pData != (const void *)first_data,
          "second video frame reused the first buffer");
    CHECK(second.timeStamp > frame.timeStamp, "video timestamps did not advance (%llu -> %llu)",
          (unsigned long long)frame.timeStamp, (unsigned long long)second.timeStamp);

    CHECK(wait_audio(player, &frame, 500), "no audio frame");
    CHECK(frame.pData != NULL && frame.details.audio.size > 0, "audio frame is empty");
    CHECK(frame.details.audio.channelCount == 2 && frame.details.audio.sampleRate == 48000,
          "audio frame details are wrong");
    if (frame.pData) {
        const int16_t *samples = (const int16_t *)frame.pData;
        uint32_t count = frame.details.audio.size / sizeof(int16_t);
        uint32_t nonzero = 0;

        for (uint32_t i = 0; i < count; i++)
            nonzero += samples[i] != 0;
        CHECK(nonzero > count / 4, "audio frame is silent (%u/%u)", nonzero, count);
    }

    CHECK(sceAvPlayerPause(player) == 0, "pause failed");
    CHECK(event_seen(4), "pause event missing");
    CHECK(sceAvPlayerIsActive(player) == SCE_FALSE, "player still active after pause");
    CHECK(sceAvPlayerGetVideoData(player, &frame) == SCE_FALSE, "frame while paused");
    {
        uint64_t before = sceAvPlayerCurrentTime(player);

        usleep(30000);
        CHECK(sceAvPlayerCurrentTime(player) == before, "time advanced while paused");
    }
    CHECK(sceAvPlayerResume(player) == 0, "resume failed");
    CHECK(sceAvPlayerIsActive(player) == SCE_TRUE, "player not active after resume");

    CHECK(sceAvPlayerJumpToTime(player, 600) == 0, "jump failed");
    CHECK(sceAvPlayerCurrentTime(player) >= 600, "current time did not jump");
    CHECK(wait_video(player, &frame, 560, 500), "no video frame after seek (ts %llu)",
          (unsigned long long)frame.timeStamp);

    CHECK(sceAvPlayerSetTrickSpeed(player, SCE_AVPLAYER_TRICK_SPEED_FAST_FORWARD_2X) == 0,
          "trick speed failed");
    CHECK(sceAvPlayerSetLooping(player, SCE_TRUE) == 0, "looping failed");

    CHECK(sceAvPlayerDisableStream(player, 0) == 0, "disable video failed");
    CHECK(sceAvPlayerGetVideoData(player, &frame) == SCE_FALSE, "disabled video produced a frame");
    CHECK(sceAvPlayerEnableStream(player, 0) == 0, "enable video failed");
    CHECK(sceAvPlayerDisableStream(player, 1) == 0, "disable audio failed");
    CHECK(sceAvPlayerGetAudioData(player, &frame) == SCE_FALSE, "disabled audio produced a frame");
    CHECK(sceAvPlayerEnableStream(player, 1) == 0, "enable audio failed");

    CHECK(sceAvPlayerStop(player) == 0, "stop failed");
    CHECK(event_seen(1), "stop event missing");
    CHECK(sceAvPlayerIsActive(player) == SCE_FALSE, "player active after stop");
    CHECK(sceAvPlayerClose(player) == 0, "close failed");
    CHECK(sceAvPlayerClose(player) < 0, "double close was accepted");

    CHECK(g_tex_alloc_count > 0 && g_tex_free_count == g_tex_alloc_count,
          "texture allocations leaked (%d/%d)", g_tex_free_count, g_tex_alloc_count);
    CHECK(g_alloc_count > 0 && g_free_count == g_alloc_count, "generic allocations leaked (%d/%d)",
          g_free_count, g_alloc_count);
    return 0;
}

static int test_autostart_and_eof(void)
{
    SceAvPlayerInitData init_data;
    SceAvPlayerHandle player;
    bool ended = false;

    g_event_count = 0;
    memset(&init_data, 0, sizeof(init_data));
    init_data.fileReplacement.open = cb_open;
    init_data.fileReplacement.close = cb_close;
    init_data.fileReplacement.readOffset = cb_read;
    init_data.fileReplacement.size = cb_size;
    init_data.eventReplacement.eventCallback = cb_event;
    init_data.autoStart = SCE_TRUE;

    player = sceAvPlayerInit(&init_data);
    CHECK(player >= 0, "autostart init failed");
    if (player < 0)
        return 1;
    CHECK(sceAvPlayerAddSource(player, "embedded.mp4") == 0, "autostart add source failed");
    CHECK(event_seen(2) && event_seen(3), "autostart did not fire ready/play");
    CHECK(sceAvPlayerIsActive(player) == SCE_TRUE, "autostart player is not active");
    CHECK(sceAvPlayerJumpToTime(player, 1700) == 0, "autostart jump failed");
    for (int waited = 0; waited < 1000; waited++) {
        if (sceAvPlayerIsActive(player) == SCE_FALSE) {
            ended = true;
            break;
        }
        usleep(5000);
    }
    CHECK(ended, "player did not finish at end of stream");
    CHECK(event_seen(1), "end of stream did not fire stop event");
    CHECK(sceAvPlayerClose(player) == 0, "autostart close failed");
    return 0;
}

static int test_direct_path(const char *source_root)
{
    char root[] = "/tmp/v2n-avplayer-XXXXXX";
    SceAvPlayerInitData init_data;
    SceAvPlayerStreamInfo stream;
    SceAvPlayerHandle player;

    if (!mkdtemp(root)) {
        fprintf(stderr, "mkdtemp failed\n");
        return 1;
    }
    if (host_fs_init(root, source_root) != 0) {
        fprintf(stderr, "host_fs_init failed\n");
        return 1;
    }

    memset(&init_data, 0, sizeof(init_data));
    player = sceAvPlayerInit(&init_data);
    CHECK(player >= 0, "direct init failed");
    if (player < 0)
        return 1;
    CHECK(sceAvPlayerAddSource(player, "app0:tests/assets/avplayer-fixture.mp4") == 0,
          "app0 source failed");
    memset(&stream, 0, sizeof(stream));
    CHECK(sceAvPlayerGetStreamInfo(player, 0, &stream) == 0 &&
              stream.details.video.width == 160 && stream.details.video.height == 96,
          "app0 stream info failed");
    CHECK(sceAvPlayerClose(player) == 0, "direct close failed");

    player = sceAvPlayerInit(&init_data);
    CHECK(player >= 0, "relative init failed");
    if (player >= 0) {
        CHECK(sceAvPlayerAddSource(player, "tests/assets/AVPLAYER-FIXTURE.MP4") == 0,
              "app-relative case-insensitive source failed");
        CHECK(sceAvPlayerClose(player) == 0, "relative close failed");
    }

    {
        char path[PATH_MAX];
        const char *title = host_fs_title_id();

        snprintf(path, sizeof(path), "%s/savedata/%s", root, title);
        rmdir(path);
        snprintf(path, sizeof(path), "%s/savedata", root);
        rmdir(path);
        snprintf(path, sizeof(path), "%s/ux0", root);
        rmdir(path);
        rmdir(root);
    }
    return 0;
}

int main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: %s <fixture.mp4> <source-root>\n", argv[0]);
        return 2;
    }
    g_fixture_path = argv[1];

    failures += check_export(0xFA10CE65, 0x4C847ADF, "sceAvPlayerInit");
    failures += check_export(0xFA10CE65, 0x8BC3221B, "sceAvPlayerGetVideoData");

    failures += test_callbacks();
    failures += test_autostart_and_eof();
    failures += test_direct_path(argv[2]);

    return test_status("avplayer_smoke");
}
