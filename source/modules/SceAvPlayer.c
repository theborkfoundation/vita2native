/*
 * SceAvPlayer: native H.264/AAC playback through a minimal static FFmpeg.
 *
 * Sources are loaded through the guest's file-replacement callbacks (or a
 * resolved host path) into a memory buffer on the calling thread, so the
 * decode worker never has to call guest code from a host thread. A worker
 * decodes video to NV12 and audio to interleaved S16 chunks into small
 * bounded queues; the Get* calls deliver them paced by the playback clock
 * and copy them into guest-allocated frame rings. Stream info, seek, trick
 * speed, looping, pause/resume and stream enable/disable follow the Vita API.
 */
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <psp2/avplayer.h>

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/frame.h>
#include <libavutil/mem.h>
#include <libswresample/swresample.h>

#include "fs.h"
#include "host.h"
#include "module.h"

#define AVPLAYER_MAX_PLAYERS       4
#define AVPLAYER_MAX_VIDEO_BUFFERS 16
#define AVPLAYER_AUDIO_RING        4
#define AVPLAYER_AUDIO_BUF_SIZE    8192
#define AVPLAYER_VIDEO_QUEUE       4
#define AVPLAYER_AUDIO_QUEUE       16
#define AVPLAYER_IO_BUFFER_SIZE    32768
#define AVPLAYER_VIDEO_LEAD_MS     4
#define AVPLAYER_AUDIO_LEAD_MS     40
#define AVPLAYER_PREROLL_MS        3000
#define AVPLAYER_DECODE_THREADS    2
#define AVPLAYER_DEFAULT_WIDTH     960
#define AVPLAYER_DEFAULT_HEIGHT    544
#define AVPLAYER_DEFAULT_RATE      48000
#define AVPLAYER_AUDIO_FRAME_SIZE  1024
#define AVPLAYER_LANGUAGE_ENG      0x00474E45u /* "ENG\0" on little-endian */

typedef struct {
    uint8_t *data;
    uint32_t size;
    int width, height;
    int64_t pts_ms;
} VideoItem;

typedef struct {
    uint8_t *data;
    uint32_t size;
    int64_t pts_ms;
    int64_t duration_ms;
    uint32_t sample_rate;
    uint16_t channels;
} AudioItem;

typedef enum {
    AV_ALLOC_MALLOC = 0,
    AV_ALLOC_GENERIC,
    AV_ALLOC_TEXTURE,
} AvAllocKind;

typedef struct {
    uint8_t *ptr;
    uint32_t size;
    AvAllocKind kind;
} AvRingBuffer;

typedef struct {
    const uint8_t *data;
    size_t size;
    size_t pos;
} AvMemReader;

typedef struct {
    bool active;
    bool paused;
    bool looping;
    bool video_enabled;
    bool audio_enabled;
    bool have_source;
    bool auto_start;
    bool ended;
    bool abort;
    bool seek_pending;
    bool worker_running;
    bool worker_failed;
    bool eof_reached;

    int trick_speed;
    uint32_t num_video_buffers;
    uint64_t clock_base_ms;
    uint64_t resume_ns;
    uint64_t duration_ms;
    uint64_t start_time_ms;
    uint64_t video_start_ms;
    uint64_t audio_start_ms;
    uint64_t media_end_ms;

    SceAvPlayerMemReplacement memory;
    SceAvPlayerFileReplacement file;
    SceAvPlayerEventReplacement event;

    uint8_t *source_data;
    size_t source_size;
    char source_path[256];

    bool has_video;
    bool has_audio;
    int video_stream_index;
    int audio_stream_index;
    uint32_t video_width;
    uint32_t video_height;
    float video_aspect;
    uint32_t audio_sample_rate;
    uint32_t audio_channels;
    uint32_t audio_frame_size;

    AvRingBuffer video_ring[AVPLAYER_MAX_VIDEO_BUFFERS];
    unsigned int video_ring_count;
    unsigned int video_ring_index;
    uint32_t video_ring_size;

    AvRingBuffer audio_ring[AVPLAYER_AUDIO_RING];
    unsigned int audio_ring_count;
    unsigned int audio_ring_index;
    uint32_t audio_ring_size;

    VideoItem video_q[AVPLAYER_VIDEO_QUEUE];
    unsigned int video_q_head;
    unsigned int video_q_tail;
    unsigned int video_q_count;
    AudioItem audio_q[AVPLAYER_AUDIO_QUEUE];
    unsigned int audio_q_head;
    unsigned int audio_q_tail;
    unsigned int audio_q_count;

    int64_t seek_target_ms;
    uint64_t seek_serial;
} AvPlayerState;

typedef struct {
    bool used;
    bool sync_ready;
    pthread_mutex_t lock;
    pthread_cond_t cond;
    pthread_t worker;
    AvPlayerState s;
} AvPlayer;

typedef struct {
    AVFormatContext *fmt;
    AVIOContext *avio;
    AvMemReader *reader;
    AVCodecContext *vctx;
    AVCodecContext *actx;
    SwrContext *swr;
    AVPacket *pkt;
    AVFrame *vframe;
    AVFrame *aframe;
    int out_rate;
    int out_channels;
    bool warned_video_format;
    bool audio_convert_failed;
} WorkerCtx;

typedef struct {
    int64_t video_end_ms;
    int64_t audio_end_ms;
    int64_t drop_until_ms;
} DecodeState;

typedef struct {
    uint8_t *data;
    size_t size;
    bool has_video;
    bool has_audio;
    int video_index;
    int audio_index;
    uint32_t width;
    uint32_t height;
    float aspect;
    uint32_t sample_rate;
    uint32_t channels;
    uint32_t audio_frame_size;
    uint64_t duration_ms;
    uint64_t start_time_ms;
    uint64_t video_start_ms;
    uint64_t audio_start_ms;
} SourceMeta;

static AvPlayer g_players[AVPLAYER_MAX_PLAYERS];
static pthread_once_t g_ffmpeg_once = PTHREAD_ONCE_INIT;

static const AVRational k_ms_q = { 1, 1000 };

static void avplayer_ffmpeg_init(void)
{
    av_log_set_level(AV_LOG_ERROR);
}

static AvPlayer *player_get(SceAvPlayerHandle handle)
{
    int index = (int)handle - 1;

    if (index < 0 || index >= AVPLAYER_MAX_PLAYERS || !g_players[index].used)
        return NULL;
    return &g_players[index];
}

static void player_fire_event(AvPlayer *player, int32_t event_id)
{
    SceAvPlayerEventCallback callback = player->s.event.eventCallback;

    if (callback)
        callback(player->s.event.objectPointer, event_id, 0, NULL);
}

static void video_item_free(VideoItem *item)
{
    if (item->data)
        av_free(item->data);
    memset(item, 0, sizeof(*item));
}

static void audio_item_free(AudioItem *item)
{
    if (item->data)
        av_free(item->data);
    memset(item, 0, sizeof(*item));
}

static void clear_queues_locked(AvPlayer *player)
{
    AvPlayerState *s = &player->s;

    while (s->video_q_count > 0) {
        video_item_free(&s->video_q[s->video_q_head]);
        s->video_q_head = (s->video_q_head + 1) % AVPLAYER_VIDEO_QUEUE;
        s->video_q_count--;
    }
    s->video_q_head = s->video_q_tail = 0;

    while (s->audio_q_count > 0) {
        audio_item_free(&s->audio_q[s->audio_q_head]);
        s->audio_q_head = (s->audio_q_head + 1) % AVPLAYER_AUDIO_QUEUE;
        s->audio_q_count--;
    }
    s->audio_q_head = s->audio_q_tail = 0;
}

static uint8_t *buffer_alloc(AvPlayer *player, size_t size, bool texture, AvAllocKind *kind)
{
    AvPlayerState *s = &player->s;
    void *ptr = NULL;

    if (texture) {
        if (s->memory.allocateTexture) {
            ptr = s->memory.allocateTexture(s->memory.objectPointer, 64, (uint32_t)size);
            if (ptr)
                *kind = AV_ALLOC_TEXTURE;
        } else if (s->memory.allocate) {
            ptr = s->memory.allocate(s->memory.objectPointer, 64, (uint32_t)size);
            if (ptr)
                *kind = AV_ALLOC_GENERIC;
        }
    } else {
        if (s->memory.allocate) {
            ptr = s->memory.allocate(s->memory.objectPointer, 64, (uint32_t)size);
            if (ptr)
                *kind = AV_ALLOC_GENERIC;
        } else if (s->memory.allocateTexture) {
            ptr = s->memory.allocateTexture(s->memory.objectPointer, 64, (uint32_t)size);
            if (ptr)
                *kind = AV_ALLOC_TEXTURE;
        }
    }

    if (!ptr && !s->memory.allocate && !s->memory.allocateTexture) {
        ptr = malloc(size);
        if (ptr)
            *kind = AV_ALLOC_MALLOC;
    }
    return ptr;
}

static void buffer_free(AvPlayer *player, AvRingBuffer *buffer)
{
    AvPlayerState *s = &player->s;

    if (!buffer->ptr)
        return;
    switch (buffer->kind) {
    case AV_ALLOC_TEXTURE:
        if (s->memory.deallocateTexture)
            s->memory.deallocateTexture(s->memory.objectPointer, buffer->ptr);
        else
            free(buffer->ptr);
        break;
    case AV_ALLOC_GENERIC:
        if (s->memory.deallocate)
            s->memory.deallocate(s->memory.objectPointer, buffer->ptr);
        else
            free(buffer->ptr);
        break;
    default:
        free(buffer->ptr);
        break;
    }
    memset(buffer, 0, sizeof(*buffer));
}

static void free_video_ring_locked(AvPlayer *player)
{
    for (unsigned int i = 0; i < AVPLAYER_MAX_VIDEO_BUFFERS; i++)
        buffer_free(player, &player->s.video_ring[i]);
    player->s.video_ring_count = 0;
    player->s.video_ring_index = 0;
    player->s.video_ring_size = 0;
}

static void free_audio_ring_locked(AvPlayer *player)
{
    for (unsigned int i = 0; i < AVPLAYER_AUDIO_RING; i++)
        buffer_free(player, &player->s.audio_ring[i]);
    player->s.audio_ring_count = 0;
    player->s.audio_ring_index = 0;
    player->s.audio_ring_size = 0;
}

static bool ensure_video_ring_locked(AvPlayer *player, int width, int height)
{
    AvPlayerState *s = &player->s;
    size_t need = (size_t)width * (size_t)height * 3 / 2;
    unsigned int count;

    if (width <= 0 || height <= 0 || need == 0)
        return false;
    if (s->video_ring[0].ptr && s->video_ring_size >= need)
        return true;

    free_video_ring_locked(player);
    count = s->num_video_buffers;
    if (count < 2)
        count = 2;
    if (count > AVPLAYER_MAX_VIDEO_BUFFERS)
        count = AVPLAYER_MAX_VIDEO_BUFFERS;

    for (unsigned int i = 0; i < count; i++) {
        AvAllocKind kind = AV_ALLOC_MALLOC;
        uint8_t *ptr = buffer_alloc(player, need, true, &kind);

        if (!ptr) {
            free_video_ring_locked(player);
            return false;
        }
        s->video_ring[i].ptr = ptr;
        s->video_ring[i].size = (uint32_t)need;
        s->video_ring[i].kind = kind;
    }
    s->video_ring_count = count;
    s->video_ring_size = (uint32_t)need;
    s->video_ring_index = 0;
    return true;
}

static bool ensure_audio_ring_locked(AvPlayer *player, size_t need)
{
    AvPlayerState *s = &player->s;

    if (need < AVPLAYER_AUDIO_BUF_SIZE)
        need = AVPLAYER_AUDIO_BUF_SIZE;
    if (s->audio_ring[0].ptr && s->audio_ring_size >= need)
        return true;

    free_audio_ring_locked(player);
    for (unsigned int i = 0; i < AVPLAYER_AUDIO_RING; i++) {
        AvAllocKind kind = AV_ALLOC_MALLOC;
        uint8_t *ptr = buffer_alloc(player, need, false, &kind);

        if (!ptr) {
            free_audio_ring_locked(player);
            return false;
        }
        s->audio_ring[i].ptr = ptr;
        s->audio_ring[i].size = (uint32_t)need;
        s->audio_ring[i].kind = kind;
    }
    s->audio_ring_count = AVPLAYER_AUDIO_RING;
    s->audio_ring_size = (uint32_t)need;
    s->audio_ring_index = 0;
    return true;
}

static uint64_t clock_ms_locked(const AvPlayerState *s, uint64_t now_ns)
{
    uint64_t ms = s->clock_base_ms;

    if (s->active && !s->paused && now_ns >= s->resume_ns) {
        uint64_t elapsed_ms = (now_ns - s->resume_ns) / 1000000ull;
        int speed = s->trick_speed > 0 ? s->trick_speed : 100;

        ms += elapsed_ms * (uint64_t)speed / 100ull;
    }
    return ms;
}

/* Returns an event id to fire after dropping the lock, or 0. */
static int player_update_locked(AvPlayer *player, uint64_t now_ns)
{
    AvPlayerState *s = &player->s;
    uint64_t ms;
    uint64_t duration;

    if (!s->active || s->paused || !s->have_source)
        return 0;

    ms = clock_ms_locked(s, now_ns);
    duration = s->duration_ms;

    if (duration == 0 && s->eof_reached && s->media_end_ms > 0 &&
        s->video_q_count == 0 && s->audio_q_count == 0) {
        duration = s->media_end_ms;
    }
    if (!duration || ms < duration)
        return 0;

    if (s->looping) {
        s->seek_target_ms = 0;
        s->seek_pending = true;
        clear_queues_locked(player);
        s->clock_base_ms = 0;
        s->resume_ns = now_ns;
        s->eof_reached = false;
        s->media_end_ms = 0;
        pthread_cond_broadcast(&player->cond);
        return 0;
    }

    if (s->eof_reached && s->video_q_count == 0 && s->audio_q_count == 0) {
        s->clock_base_ms = duration;
        s->resume_ns = now_ns;
        s->active = false;
        s->paused = false;
        s->ended = true;
        return 1; /* stop */
    }
    if (ms >= duration + 1000) {
        /* Do not let a stalled decoder keep the player active forever. */
        s->clock_base_ms = duration;
        s->resume_ns = now_ns;
        s->active = false;
        s->paused = false;
        s->ended = true;
        return 1;
    }
    return 0;
}

static int mem_read_packet(void *opaque, uint8_t *buf, int buf_size)
{
    AvMemReader *reader = opaque;
    size_t left;
    size_t count;

    if (!reader || buf_size <= 0)
        return AVERROR(EINVAL);
    left = reader->size - reader->pos;
    if (left == 0)
        return AVERROR_EOF;
    count = (size_t)buf_size;
    if (count > left)
        count = left;
    memcpy(buf, reader->data + reader->pos, count);
    reader->pos += count;
    return (int)count;
}

static int64_t mem_seek(void *opaque, int64_t offset, int whence)
{
    AvMemReader *reader = opaque;
    int64_t base;
    int64_t pos;

    if (!reader)
        return AVERROR(EINVAL);
    whence &= ~AVSEEK_FORCE;
    if (whence == AVSEEK_SIZE)
        return (int64_t)reader->size;
    if (whence == SEEK_SET)
        base = 0;
    else if (whence == SEEK_CUR)
        base = (int64_t)reader->pos;
    else if (whence == SEEK_END)
        base = (int64_t)reader->size;
    else
        return AVERROR(EINVAL);
    pos = base + offset;
    if (pos < 0 || (uint64_t)pos > reader->size)
        return AVERROR(EINVAL);
    reader->pos = (size_t)pos;
    return pos;
}

static void free_source_bytes(AvPlayerState *s)
{
    free(s->source_data);
    s->source_data = NULL;
    s->source_size = 0;
}

static bool load_file_bytes(AvPlayer *player, const char *filename, uint8_t **out_data,
                            size_t *out_size)
{
    AvPlayerState *s = &player->s;

    *out_data = NULL;
    *out_size = 0;

    if (s->file.open && s->file.close && s->file.readOffset && s->file.size) {
        uint64_t declared;
        uint8_t *data = NULL;
        size_t offset = 0;
        int open_ret;

        open_ret = s->file.open(s->file.objectPointer, filename);
        if (open_ret < 0) {
            fprintf(stderr, "SceAvPlayer: file callback open failed (%d) for '%s'\n", open_ret,
                    filename);
            return false;
        }
        declared = s->file.size(s->file.objectPointer);
        if (declared == 0 || declared > (uint64_t)SIZE_MAX) {
            s->file.close(s->file.objectPointer);
            return false;
        }
        data = malloc((size_t)declared);
        if (!data) {
            s->file.close(s->file.objectPointer);
            return false;
        }
        while (offset < (size_t)declared) {
            uint32_t want = (uint32_t)((size_t)declared - offset);
            int got;

            if (want > 512 * 1024u)
                want = 512 * 1024u;
            got = s->file.readOffset(s->file.objectPointer, data + offset, (uint64_t)offset, want);
            if (got <= 0)
                break;
            offset += (size_t)got;
        }
        s->file.close(s->file.objectPointer);
        if (offset == 0) {
            free(data);
            return false;
        }
        if (offset != (size_t)declared) {
            fprintf(stderr, "SceAvPlayer: file callback read %zu of %llu bytes for '%s'\n", offset,
                    (unsigned long long)declared, filename);
        }
        *out_data = data;
        *out_size = offset;
        return true;
    }

    {
        char resolved[PATH_MAX];
        char vita_path[PATH_MAX];
        FILE *file = NULL;
        long length;
        uint8_t *data;

        if (host_fs_resolve_path(filename, resolved, sizeof(resolved)) == 0)
            file = fopen(resolved, "rb");
        if (!file && filename[0] != '/' && !strchr(filename, ':')) {
            if (snprintf(vita_path, sizeof(vita_path), "app0:%s", filename) <
                    (int)sizeof(vita_path) &&
                host_fs_resolve_path(vita_path, resolved, sizeof(resolved)) == 0) {
                file = fopen(resolved, "rb");
            }
        }
        if (!file) {
            fprintf(stderr, "SceAvPlayer: cannot open '%s'\n", filename);
            return false;
        }
        if (fseek(file, 0, SEEK_END) != 0 || (length = ftell(file)) <= 0 ||
            fseek(file, 0, SEEK_SET) != 0) {
            fclose(file);
            return false;
        }
        data = malloc((size_t)length);
        if (!data) {
            fclose(file);
            return false;
        }
        if (fread(data, 1, (size_t)length, file) != (size_t)length) {
            free(data);
            fclose(file);
            return false;
        }
        fclose(file);
        *out_data = data;
        *out_size = (size_t)length;
        return true;
    }
}

static uint64_t stream_start_ms(const AVStream *stream)
{
    if (!stream || stream->start_time == AV_NOPTS_VALUE)
        return 0;
    if (stream->start_time < 0)
        return 0;
    return (uint64_t)av_rescale_q(stream->start_time, stream->time_base, k_ms_q);
}

static bool probe_source(AvPlayer *player, uint8_t *data, size_t size, SourceMeta *meta)
{
    AvMemReader *reader = NULL;
    AVIOContext *avio = NULL;
    AVFormatContext *fmt = NULL;
    uint8_t *io_buffer = NULL;
    bool ok = false;

    (void)player;
    memset(meta, 0, sizeof(*meta));
    meta->video_index = -1;
    meta->audio_index = -1;

    reader = av_malloc(sizeof(*reader));
    io_buffer = av_malloc(AVPLAYER_IO_BUFFER_SIZE);
    if (!reader || !io_buffer)
        goto done;
    reader->data = data;
    reader->size = size;
    reader->pos = 0;

    avio = avio_alloc_context(io_buffer, AVPLAYER_IO_BUFFER_SIZE, 0, reader, mem_read_packet, NULL,
                              mem_seek);
    if (!avio)
        goto done;
    io_buffer = NULL;
    avio->seekable = AVIO_SEEKABLE_NORMAL;

    fmt = avformat_alloc_context();
    if (!fmt)
        goto done;
    fmt->pb = avio;
    fmt->flags |= AVFMT_FLAG_CUSTOM_IO;

    if (avformat_open_input(&fmt, NULL, NULL, NULL) < 0)
        goto done;
    if (avformat_find_stream_info(fmt, NULL) < 0)
        goto done;

    for (unsigned int i = 0; i < fmt->nb_streams; i++) {
        AVStream *stream = fmt->streams[i];
        AVCodecParameters *par = stream->codecpar;
        const AVCodec *decoder;

        if (par->codec_type == AVMEDIA_TYPE_VIDEO && meta->video_index < 0 &&
            !(stream->disposition & AV_DISPOSITION_ATTACHED_PIC)) {
            decoder = avcodec_find_decoder(par->codec_id);
            if (decoder && par->width > 0 && par->height > 0) {
                meta->video_index = (int)i;
                meta->has_video = true;
                meta->width = (uint32_t)par->width;
                meta->height = (uint32_t)par->height;
            }
        } else if (par->codec_type == AVMEDIA_TYPE_AUDIO && meta->audio_index < 0) {
            decoder = avcodec_find_decoder(par->codec_id);
            if (decoder) {
                int channels = par->ch_layout.nb_channels;

                meta->audio_index = (int)i;
                meta->has_audio = true;
                meta->sample_rate = par->sample_rate > 0 ? (uint32_t)par->sample_rate
                                                         : AVPLAYER_DEFAULT_RATE;
                meta->channels = channels == 1 ? 1 : 2;
                meta->audio_frame_size = AVPLAYER_AUDIO_FRAME_SIZE * meta->channels * 2;
            }
        }
    }
    if (!meta->has_video && !meta->has_audio)
        goto done;

    if (meta->has_video) {
        AVStream *vstream = fmt->streams[meta->video_index];
        AVRational sar = vstream->sample_aspect_ratio;

        if (sar.num <= 0 || sar.den <= 0)
            sar = vstream->codecpar->sample_aspect_ratio;
        if (sar.num > 0 && sar.den > 0)
            meta->aspect = (float)meta->width * (float)sar.num / ((float)meta->height * (float)sar.den);
        else
            meta->aspect = (float)meta->width / (float)meta->height;
        meta->video_start_ms = stream_start_ms(vstream);
    }
    if (meta->has_audio)
        meta->audio_start_ms = stream_start_ms(fmt->streams[meta->audio_index]);

    if (fmt->duration != AV_NOPTS_VALUE && fmt->duration > 0)
        meta->duration_ms = (uint64_t)((fmt->duration + 500) / 1000);
    else if (meta->has_video && fmt->streams[meta->video_index]->duration != AV_NOPTS_VALUE &&
             fmt->streams[meta->video_index]->duration > 0) {
        meta->duration_ms = (uint64_t)av_rescale_q(fmt->streams[meta->video_index]->duration,
                                                   fmt->streams[meta->video_index]->time_base, k_ms_q);
    }
    if (fmt->start_time != AV_NOPTS_VALUE && fmt->start_time > 0)
        meta->start_time_ms = (uint64_t)((fmt->start_time + 500) / 1000);

    meta->data = data;
    meta->size = size;
    ok = true;

done:
    if (fmt)
        avformat_close_input(&fmt);
    if (avio) {
        av_freep(&avio->buffer);
        avio_context_free(&avio);
    } else if (io_buffer) {
        av_free(io_buffer);
    }
    if (reader)
        av_free(reader);
    return ok;
}

static void worker_close(WorkerCtx *ctx)
{
    if (ctx->vctx)
        avcodec_free_context(&ctx->vctx);
    if (ctx->actx)
        avcodec_free_context(&ctx->actx);
    if (ctx->swr)
        swr_free(&ctx->swr);
    if (ctx->vframe)
        av_frame_free(&ctx->vframe);
    if (ctx->aframe)
        av_frame_free(&ctx->aframe);
    if (ctx->pkt)
        av_packet_free(&ctx->pkt);
    if (ctx->fmt)
        avformat_close_input(&ctx->fmt);
    if (ctx->avio) {
        av_freep(&ctx->avio->buffer);
        avio_context_free(&ctx->avio);
    }
    if (ctx->reader)
        av_free(ctx->reader);
    memset(ctx, 0, sizeof(*ctx));
}

static bool worker_open(AvPlayer *player, WorkerCtx *ctx)
{
    AvPlayerState *s = &player->s;
    uint8_t *io_buffer = NULL;

    memset(ctx, 0, sizeof(*ctx));
    ctx->out_rate = s->audio_sample_rate ? (int)s->audio_sample_rate : AVPLAYER_DEFAULT_RATE;
    ctx->out_channels = s->audio_channels ? (int)s->audio_channels : 2;

    ctx->reader = av_malloc(sizeof(*ctx->reader));
    io_buffer = av_malloc(AVPLAYER_IO_BUFFER_SIZE);
    if (!ctx->reader || !io_buffer)
        goto fail;
    ctx->reader->data = s->source_data;
    ctx->reader->size = s->source_size;
    ctx->reader->pos = 0;

    ctx->avio = avio_alloc_context(io_buffer, AVPLAYER_IO_BUFFER_SIZE, 0, ctx->reader,
                                   mem_read_packet, NULL, mem_seek);
    if (!ctx->avio)
        goto fail;
    io_buffer = NULL;
    ctx->avio->seekable = AVIO_SEEKABLE_NORMAL;

    ctx->fmt = avformat_alloc_context();
    if (!ctx->fmt)
        goto fail;
    ctx->fmt->pb = ctx->avio;
    ctx->fmt->flags |= AVFMT_FLAG_CUSTOM_IO;
    if (avformat_open_input(&ctx->fmt, NULL, NULL, NULL) < 0)
        goto fail;
    if (avformat_find_stream_info(ctx->fmt, NULL) < 0)
        goto fail;

    if (s->has_video && s->video_stream_index >= 0 &&
        (unsigned int)s->video_stream_index < ctx->fmt->nb_streams) {
        AVStream *stream = ctx->fmt->streams[s->video_stream_index];
        const AVCodec *codec = avcodec_find_decoder(stream->codecpar->codec_id);

        if (!codec)
            goto fail;
        ctx->vctx = avcodec_alloc_context3(codec);
        if (!ctx->vctx)
            goto fail;
        if (avcodec_parameters_to_context(ctx->vctx, stream->codecpar) < 0)
            goto fail;
        ctx->vctx->pkt_timebase = stream->time_base;
        ctx->vctx->thread_count = AVPLAYER_DECODE_THREADS;
        if (avcodec_open2(ctx->vctx, codec, NULL) < 0)
            goto fail;
    }

    if (s->has_audio && s->audio_stream_index >= 0 &&
        (unsigned int)s->audio_stream_index < ctx->fmt->nb_streams) {
        AVStream *stream = ctx->fmt->streams[s->audio_stream_index];
        const AVCodec *codec = avcodec_find_decoder(stream->codecpar->codec_id);

        if (!codec)
            goto fail;
        ctx->actx = avcodec_alloc_context3(codec);
        if (!ctx->actx)
            goto fail;
        if (avcodec_parameters_to_context(ctx->actx, stream->codecpar) < 0)
            goto fail;
        ctx->actx->pkt_timebase = stream->time_base;
        ctx->actx->thread_count = 1;
        if (avcodec_open2(ctx->actx, codec, NULL) < 0)
            goto fail;
    }

    ctx->pkt = av_packet_alloc();
    ctx->vframe = av_frame_alloc();
    ctx->aframe = av_frame_alloc();
    if (!ctx->pkt || !ctx->vframe || !ctx->aframe)
        goto fail;
    return true;

fail:
    if (io_buffer)
        av_free(io_buffer);
    worker_close(ctx);
    return false;
}

static bool queue_push_video(AvPlayer *player, VideoItem *item)
{
    AvPlayerState *s = &player->s;

    pthread_mutex_lock(&player->lock);
    for (;;) {
        if (s->abort || s->seek_pending) {
            pthread_mutex_unlock(&player->lock);
            video_item_free(item);
            return false;
        }
        if (!s->video_enabled) {
            pthread_mutex_unlock(&player->lock);
            video_item_free(item);
            return true;
        }
        if (s->video_q_count < AVPLAYER_VIDEO_QUEUE)
            break;
        pthread_cond_wait(&player->cond, &player->lock);
    }
    s->video_q[s->video_q_tail] = *item;
    s->video_q_tail = (s->video_q_tail + 1) % AVPLAYER_VIDEO_QUEUE;
    s->video_q_count++;
    pthread_cond_broadcast(&player->cond);
    pthread_mutex_unlock(&player->lock);
    return true;
}

static bool queue_push_audio(AvPlayer *player, AudioItem *item)
{
    AvPlayerState *s = &player->s;

    pthread_mutex_lock(&player->lock);
    for (;;) {
        if (s->abort || s->seek_pending) {
            pthread_mutex_unlock(&player->lock);
            audio_item_free(item);
            return false;
        }
        if (!s->audio_enabled) {
            pthread_mutex_unlock(&player->lock);
            audio_item_free(item);
            return true;
        }
        if (s->audio_q_count < AVPLAYER_AUDIO_QUEUE)
            break;
        pthread_cond_wait(&player->cond, &player->lock);
    }
    s->audio_q[s->audio_q_tail] = *item;
    s->audio_q_tail = (s->audio_q_tail + 1) % AVPLAYER_AUDIO_QUEUE;
    s->audio_q_count++;
    pthread_cond_broadcast(&player->cond);
    pthread_mutex_unlock(&player->lock);
    return true;
}

static bool worker_command_pending(AvPlayer *player)
{
    bool pending;

    pthread_mutex_lock(&player->lock);
    pending = player->s.abort || player->s.seek_pending;
    pthread_mutex_unlock(&player->lock);
    return pending;
}

static int drain_video(AvPlayer *player, WorkerCtx *ctx, DecodeState *ds)
{
    AvPlayerState *s = &player->s;

    for (;;) {
        int ret = avcodec_receive_frame(ctx->vctx, ctx->vframe);
        AVFrame *frame;
        AVStream *stream;
        int64_t pts_ms;
        int64_t duration_ms;
        int width, height;
        size_t y_size, total;
        uint8_t *nv12;
        VideoItem item;

        if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF)
            return 1;
        if (ret < 0)
            return 1;

        frame = ctx->vframe;
        stream = ctx->fmt->streams[s->video_stream_index];
        if (frame->best_effort_timestamp != AV_NOPTS_VALUE) {
            int64_t raw = av_rescale_q(frame->best_effort_timestamp, stream->time_base, k_ms_q);
            pts_ms = raw - (int64_t)s->video_start_ms;
            if (pts_ms < 0)
                pts_ms = 0;
        } else {
            pts_ms = ds->video_end_ms;
        }
        if (frame->duration > 0) {
            duration_ms = av_rescale_q(frame->duration, stream->time_base, k_ms_q);
        } else if (stream->avg_frame_rate.num > 0 && stream->avg_frame_rate.den > 0) {
            duration_ms = 1000ll * stream->avg_frame_rate.den / stream->avg_frame_rate.num;
        } else {
            duration_ms = 40;
        }
        if (duration_ms <= 0)
            duration_ms = 40;

        width = frame->width;
        height = frame->height;
        if (width <= 0 || height <= 0 || (width & 1) || (height & 1)) {
            av_frame_unref(frame);
            continue;
        }
        if (pts_ms + duration_ms <= ds->drop_until_ms) {
            av_frame_unref(frame);
            continue;
        }
        if (frame->format != AV_PIX_FMT_YUV420P && frame->format != AV_PIX_FMT_YUVJ420P) {
            if (!ctx->warned_video_format) {
                fprintf(stderr, "SceAvPlayer: unsupported video pixel format %d\n", frame->format);
                ctx->warned_video_format = true;
            }
            av_frame_unref(frame);
            continue;
        }

        y_size = (size_t)width * (size_t)height;
        total = y_size + y_size / 2;
        nv12 = av_malloc(total);
        if (!nv12) {
            av_frame_unref(frame);
            return -1;
        }
        for (int y = 0; y < height; y++)
            memcpy(nv12 + (size_t)y * (size_t)width,
                   frame->data[0] + (size_t)y * (size_t)frame->linesize[0], (size_t)width);
        for (int y = 0; y < height / 2; y++) {
            const uint8_t *u = frame->data[1] + (size_t)y * (size_t)frame->linesize[1];
            const uint8_t *v = frame->data[2] + (size_t)y * (size_t)frame->linesize[2];
            uint8_t *dst = nv12 + y_size + (size_t)y * (size_t)width;

            for (int x = 0; x < width / 2; x++) {
                dst[x * 2] = u[x];
                dst[x * 2 + 1] = v[x];
            }
        }
        if (pts_ms + duration_ms > ds->video_end_ms)
            ds->video_end_ms = pts_ms + duration_ms;

        item.data = nv12;
        item.size = (uint32_t)total;
        item.width = width;
        item.height = height;
        item.pts_ms = pts_ms;
        av_frame_unref(frame);
        if (!queue_push_video(player, &item))
            return 0;
    }
}

static int64_t audio_pts_ms(AvPlayer *player, WorkerCtx *ctx, const AVFrame *frame, DecodeState *ds)
{
    AvPlayerState *s = &player->s;
    AVStream *stream = ctx->fmt->streams[s->audio_stream_index];
    int64_t pts_ms;

    if (frame->best_effort_timestamp != AV_NOPTS_VALUE) {
        int64_t raw = av_rescale_q(frame->best_effort_timestamp, stream->time_base, k_ms_q);
        pts_ms = raw - (int64_t)s->audio_start_ms;
        if (pts_ms < 0)
            pts_ms = 0;
    } else {
        pts_ms = ds->audio_end_ms;
    }
    return pts_ms;
}

static bool setup_swr(WorkerCtx *ctx, const AVFrame *frame)
{
    AVChannelLayout in_layout;
    AVChannelLayout out_layout;
    int ret;

    memset(&in_layout, 0, sizeof(in_layout));
    memset(&out_layout, 0, sizeof(out_layout));
    if (frame->ch_layout.nb_channels > 0)
        ret = av_channel_layout_copy(&in_layout, &frame->ch_layout);
    else {
        av_channel_layout_default(&in_layout, ctx->out_channels);
        ret = 0;
    }
    if (ret < 0)
        return false;
    av_channel_layout_default(&out_layout, ctx->out_channels);

    ret = swr_alloc_set_opts2(&ctx->swr, &out_layout, AV_SAMPLE_FMT_S16, ctx->out_rate,
                              &in_layout, (enum AVSampleFormat)frame->format,
                              frame->sample_rate > 0 ? frame->sample_rate : ctx->out_rate, 0, NULL);
    av_channel_layout_uninit(&in_layout);
    av_channel_layout_uninit(&out_layout);
    if (ret < 0 || !ctx->swr)
        return false;
    if (swr_init(ctx->swr) < 0) {
        swr_free(&ctx->swr);
        return false;
    }
    return true;
}

static int drain_audio(AvPlayer *player, WorkerCtx *ctx, DecodeState *ds)
{
    for (;;) {
        int ret = avcodec_receive_frame(ctx->actx, ctx->aframe);
        AVFrame *frame;
        int out_cap;
        int16_t *out;
        uint8_t *out_ptr;
        int out_samples;
        int64_t pts_ms;
        int64_t duration_ms;

        if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF)
            return 1;
        if (ret < 0)
            return 1;

        frame = ctx->aframe;
        if (ctx->audio_convert_failed) {
            av_frame_unref(frame);
            continue;
        }
        if (!ctx->swr) {
            if (!setup_swr(ctx, frame)) {
                fprintf(stderr, "SceAvPlayer: audio conversion setup failed\n");
                ctx->audio_convert_failed = true;
                av_frame_unref(frame);
                continue;
            }
        }

        pts_ms = audio_pts_ms(player, ctx, frame, ds);
        out_cap = swr_get_out_samples(ctx->swr, frame->nb_samples);
        if (out_cap < 0)
            out_cap = frame->nb_samples + 64;
        if (out_cap <= 0) {
            av_frame_unref(frame);
            continue;
        }
        out = av_malloc((size_t)out_cap * (size_t)ctx->out_channels * sizeof(int16_t));
        if (!out) {
            av_frame_unref(frame);
            return -1;
        }
        out_ptr = (uint8_t *)out;
        out_samples = swr_convert(ctx->swr, &out_ptr, out_cap,
                                  (const uint8_t **)frame->extended_data, frame->nb_samples);
        if (out_samples <= 0) {
            av_free(out);
            av_frame_unref(frame);
            continue;
        }
        duration_ms = (int64_t)out_samples * 1000ll / ctx->out_rate;
        if (duration_ms <= 0)
            duration_ms = 1;
        if (pts_ms + duration_ms > ds->audio_end_ms)
            ds->audio_end_ms = pts_ms + duration_ms;

        if (pts_ms + duration_ms > ds->drop_until_ms) {
            AudioItem item;

            item.data = (uint8_t *)out;
            item.size = (uint32_t)((size_t)out_samples * (size_t)ctx->out_channels *
                                   sizeof(int16_t));
            item.pts_ms = pts_ms;
            item.duration_ms = duration_ms;
            item.sample_rate = (uint32_t)ctx->out_rate;
            item.channels = (uint16_t)ctx->out_channels;
            av_frame_unref(frame);
            if (!queue_push_audio(player, &item))
                return 0;
            continue;
        }
        av_free(out);
        av_frame_unref(frame);
    }
}

static int worker_flush(AvPlayer *player, WorkerCtx *ctx, DecodeState *ds)
{
    int status = 1;

    if (ctx->vctx) {
        avcodec_send_packet(ctx->vctx, NULL);
        status = drain_video(player, ctx, ds);
        if (status <= 0)
            return status;
    }
    if (ctx->actx) {
        avcodec_send_packet(ctx->actx, NULL);
        status = drain_audio(player, ctx, ds);
        if (status <= 0)
            return status;
    }
    return 1;
}

static void worker_seek(AvPlayer *player, WorkerCtx *ctx, DecodeState *ds, int64_t target_ms)
{
    AvPlayerState *s = &player->s;
    int64_t ts = target_ms * 1000ll;
    int ret;

    ret = av_seek_frame(ctx->fmt, -1, ts, AVSEEK_FLAG_BACKWARD);
    if (ret < 0 && s->has_video && s->video_stream_index >= 0) {
        AVStream *stream = ctx->fmt->streams[s->video_stream_index];
        int64_t stream_ts = av_rescale_q(target_ms, k_ms_q, stream->time_base);

        ret = av_seek_frame(ctx->fmt, s->video_stream_index, stream_ts, AVSEEK_FLAG_BACKWARD);
    }
    if (ctx->vctx)
        avcodec_flush_buffers(ctx->vctx);
    if (ctx->actx)
        avcodec_flush_buffers(ctx->actx);
    if (ctx->swr)
        swr_free(&ctx->swr);
    ctx->audio_convert_failed = false;
    ds->video_end_ms = target_ms;
    ds->audio_end_ms = target_ms;
    ds->drop_until_ms = target_ms;
}

static void *avplayer_worker(void *arg)
{
    AvPlayer *player = arg;
    AvPlayerState *s = &player->s;
    WorkerCtx ctx;
    DecodeState ds;
    bool failed = false;

    memset(&ds, 0, sizeof(ds));
    if (!worker_open(player, &ctx)) {
        fprintf(stderr, "SceAvPlayer: failed to open playback for '%s'\n", s->source_path);
        pthread_mutex_lock(&player->lock);
        if (!s->abort) {
            s->worker_failed = true;
            s->eof_reached = true;
        }
        pthread_cond_broadcast(&player->cond);
        pthread_mutex_unlock(&player->lock);
        return NULL;
    }

    for (;;) {
        AvPlayerState *st = &player->s;
        int ret;

        pthread_mutex_lock(&player->lock);
        if (st->abort) {
            pthread_mutex_unlock(&player->lock);
            break;
        }
        if (st->seek_pending) {
            int64_t target = st->seek_target_ms;

            pthread_mutex_unlock(&player->lock);
            worker_seek(player, &ctx, &ds, target);
            pthread_mutex_lock(&player->lock);
            clear_queues_locked(player);
            st->eof_reached = false;
            st->seek_pending = false;
            st->seek_serial++;
            pthread_cond_broadcast(&player->cond);
            pthread_mutex_unlock(&player->lock);
            continue;
        }
        if (st->eof_reached) {
            while (!st->abort && !st->seek_pending)
                pthread_cond_wait(&player->cond, &player->lock);
            pthread_mutex_unlock(&player->lock);
            continue;
        }
        pthread_mutex_unlock(&player->lock);

        ret = av_read_frame(ctx.fmt, ctx.pkt);
        if (ret < 0) {
            int flush = worker_flush(player, &ctx, &ds);

            if (flush < 0) {
                failed = true;
                break;
            }
            if (flush == 0) {
                /* A seek/stop interrupted the flush; handle it at the top. */
                if (ctx.pkt)
                    av_packet_unref(ctx.pkt);
                continue;
            }
            pthread_mutex_lock(&player->lock);
            if (ds.video_end_ms > ds.audio_end_ms)
                st->media_end_ms = (uint64_t)ds.video_end_ms;
            else
                st->media_end_ms = (uint64_t)ds.audio_end_ms;
            st->eof_reached = true;
            pthread_cond_broadcast(&player->cond);
            pthread_mutex_unlock(&player->lock);
            continue;
        }

        if (ctx.vctx && ctx.pkt->stream_index == s->video_stream_index) {
            if (avcodec_send_packet(ctx.vctx, ctx.pkt) >= 0) {
                int status = drain_video(player, &ctx, &ds);

                if (status < 0) {
                    failed = true;
                    av_packet_unref(ctx.pkt);
                    break;
                }
                if (status == 0 && !worker_command_pending(player)) {
                    failed = true;
                    av_packet_unref(ctx.pkt);
                    break;
                }
            }
        } else if (ctx.actx && ctx.pkt->stream_index == s->audio_stream_index) {
            if (avcodec_send_packet(ctx.actx, ctx.pkt) >= 0) {
                int status = drain_audio(player, &ctx, &ds);

                if (status < 0) {
                    failed = true;
                    av_packet_unref(ctx.pkt);
                    break;
                }
                if (status == 0 && !worker_command_pending(player)) {
                    failed = true;
                    av_packet_unref(ctx.pkt);
                    break;
                }
            }
        }
        av_packet_unref(ctx.pkt);
    }

    worker_close(&ctx);
    if (failed) {
        pthread_mutex_lock(&player->lock);
        if (!s->abort) {
            s->worker_failed = true;
            s->eof_reached = true;
        }
        pthread_cond_broadcast(&player->cond);
        pthread_mutex_unlock(&player->lock);
    }
    return NULL;
}

static void player_worker_stop(AvPlayer *player)
{
    pthread_t worker;
    bool join = false;

    pthread_mutex_lock(&player->lock);
    if (player->s.worker_running) {
        player->s.abort = true;
        player->s.seek_pending = false;
        player->s.worker_failed = false;
        pthread_cond_broadcast(&player->cond);
        worker = player->worker;
        join = true;
    }
    pthread_mutex_unlock(&player->lock);

    if (join)
        pthread_join(worker, NULL);

    pthread_mutex_lock(&player->lock);
    if (join) {
        player->s.worker_running = false;
        player->s.abort = false;
    }
    clear_queues_locked(player);
    player->s.eof_reached = false;
    player->s.seek_pending = false;
    pthread_cond_broadcast(&player->cond);
    pthread_mutex_unlock(&player->lock);
}

static int player_start_internal(AvPlayer *player)
{
    AvPlayerState *s = &player->s;
    uint64_t now = host_monotonic_ns();
    uint64_t deadline;
    int rc;
    bool failed;

    pthread_mutex_lock(&player->lock);
    if (!s->have_source) {
        pthread_mutex_unlock(&player->lock);
        return SCE_AVPLAYER_ERROR_INVALID_PARAM;
    }
    if (s->worker_running && s->paused) {
        s->resume_ns = now;
        s->paused = false;
        s->active = true;
        s->ended = false;
        pthread_cond_broadcast(&player->cond);
        pthread_mutex_unlock(&player->lock);
        player_fire_event(player, 3); /* play */
        return 0;
    }
    if (s->worker_running && s->active && !s->paused) {
        pthread_mutex_unlock(&player->lock);
        player_fire_event(player, 3);
        return 0;
    }
    if (s->worker_running) {
        pthread_mutex_unlock(&player->lock);
        player_worker_stop(player);
        pthread_mutex_lock(&player->lock);
    }

    if (s->ended)
        s->clock_base_ms = 0;
    s->ended = false;
    s->active = true;
    s->paused = false;
    s->worker_failed = false;
    s->eof_reached = false;
    s->media_end_ms = 0;
    clear_queues_locked(player);
    s->resume_ns = now;
    s->seek_target_ms = (int64_t)s->clock_base_ms;
    s->seek_pending = s->clock_base_ms > 0;
    s->abort = false;
    s->worker_running = true;
    pthread_mutex_unlock(&player->lock);

    rc = pthread_create(&player->worker, NULL, avplayer_worker, player);
    if (rc != 0) {
        pthread_mutex_lock(&player->lock);
        s->worker_running = false;
        s->abort = false;
        s->active = false;
        pthread_mutex_unlock(&player->lock);
        return -1;
    }

    deadline = host_monotonic_ns() + (uint64_t)AVPLAYER_PREROLL_MS * 1000000ull;
    pthread_mutex_lock(&player->lock);
    while (s->worker_running && !s->worker_failed && !s->eof_reached &&
           ((s->has_video && s->video_q_count == 0) ||
            (s->has_audio && s->audio_q_count == 0))) {
        uint64_t now2 = host_monotonic_ns();
        struct timespec ts;
        uint64_t add_ns;

        if (now2 >= deadline)
            break;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        add_ns = deadline - now2;
        if (add_ns > 100ull * 1000000ull)
            add_ns = 100ull * 1000000ull;
        ts.tv_nsec += (long)add_ns;
        ts.tv_sec += ts.tv_nsec / 1000000000l;
        ts.tv_nsec %= 1000000000l;
        pthread_cond_timedwait(&player->cond, &player->lock, &ts);
    }
    failed = s->worker_failed;
    pthread_mutex_unlock(&player->lock);

    if (failed) {
        player_worker_stop(player);
        pthread_mutex_lock(&player->lock);
        s->active = false;
        s->paused = false;
        pthread_mutex_unlock(&player->lock);
        return -1;
    }
    player_fire_event(player, 3); /* play */
    return 0;
}

EXPORT(SceAvPlayer, 0x4C847ADF, SceAvPlayerHandle, sceAvPlayerInit, SceAvPlayerInitData *data)
{
    pthread_once(&g_ffmpeg_once, avplayer_ffmpeg_init);

    for (int i = 0; i < AVPLAYER_MAX_PLAYERS; i++) {
        AvPlayer *player = &g_players[i];
        pthread_mutexattr_t mutex_attr;
        pthread_condattr_t cond_attr;

        if (player->used)
            continue;
        if (!player->sync_ready) {
            pthread_mutexattr_init(&mutex_attr);
            pthread_mutexattr_settype(&mutex_attr, PTHREAD_MUTEX_RECURSIVE);
            pthread_mutex_init(&player->lock, &mutex_attr);
            pthread_mutexattr_destroy(&mutex_attr);
            pthread_condattr_init(&cond_attr);
            pthread_condattr_setclock(&cond_attr, CLOCK_MONOTONIC);
            pthread_cond_init(&player->cond, &cond_attr);
            pthread_condattr_destroy(&cond_attr);
            player->sync_ready = true;
        }

        pthread_mutex_lock(&player->lock);
        memset(&player->s, 0, sizeof(player->s));
        player->s.video_enabled = true;
        player->s.audio_enabled = true;
        player->s.trick_speed = 100;
        player->s.num_video_buffers = 2;
        player->s.video_stream_index = -1;
        player->s.audio_stream_index = -1;
        player->s.audio_sample_rate = AVPLAYER_DEFAULT_RATE;
        player->s.audio_channels = 2;
        if (data) {
            player->s.memory = data->memoryReplacement;
            player->s.file = data->fileReplacement;
            player->s.event = data->eventReplacement;
            player->s.auto_start = data->autoStart != SCE_FALSE;
            if (data->numOutputVideoFrameBuffers >= 2 &&
                data->numOutputVideoFrameBuffers <= AVPLAYER_MAX_VIDEO_BUFFERS) {
                player->s.num_video_buffers = (uint32_t)data->numOutputVideoFrameBuffers;
            }
        }
        player->used = true;
        pthread_mutex_unlock(&player->lock);
        fprintf(stderr,
                "SceAvPlayer: init handle %d callback %p file %p memory %p buffers %u auto %d\n",
                i + 1, (void *)player->s.event.eventCallback, (void *)player->s.file.open,
                (void *)player->s.memory.allocate, player->s.num_video_buffers,
                player->s.auto_start ? 1 : 0);

        return (SceAvPlayerHandle)(i + 1);
    }

    return (SceAvPlayerHandle)SCE_AVPLAYER_ERROR_OUT_OF_MEMORY;
}

EXPORT(SceAvPlayer, 0x3F51D38A, int, sceAvPlayerPostInit, SceAvPlayerHandle handle)
{
    return player_get(handle) ? 0 : SCE_AVPLAYER_ERROR_INVALID_PARAM;
}

EXPORT(SceAvPlayer, 0xBC83C8FD, int, sceAvPlayerAddSource, SceAvPlayerHandle handle,
       const char *filename)
{
    AvPlayer *player = player_get(handle);
    AvPlayerState *s;
    uint8_t *data = NULL;
    size_t size = 0;
    SourceMeta meta;
    bool ok;

    if (!player || !filename)
        return SCE_AVPLAYER_ERROR_INVALID_PARAM;
    s = &player->s;

    player_worker_stop(player);
    pthread_mutex_lock(&player->lock);
    s->active = false;
    s->paused = false;
    s->ended = false;
    s->eof_reached = false;
    s->worker_failed = false;
    s->have_source = false;
    s->has_video = false;
    s->has_audio = false;
    s->video_stream_index = -1;
    s->audio_stream_index = -1;
    s->clock_base_ms = 0;
    s->duration_ms = 0;
    s->media_end_ms = 0;
    clear_queues_locked(player);
    free_video_ring_locked(player);
    free_audio_ring_locked(player);
    free_source_bytes(s);
    pthread_mutex_unlock(&player->lock);

    if (!load_file_bytes(player, filename, &data, &size)) {
        fprintf(stderr, "SceAvPlayer: add source '%s' failed\n", filename);
        return SCE_AVPLAYER_ERROR_INVALID_PARAM;
    }
    ok = probe_source(player, data, size, &meta);
    if (!ok) {
        fprintf(stderr, "SceAvPlayer: cannot parse source '%s' (%zu bytes)\n", filename, size);
        free(data);
        return SCE_AVPLAYER_ERROR_INVALID_PARAM;
    }

    pthread_mutex_lock(&player->lock);
    s = &player->s;
    s->source_data = meta.data;
    s->source_size = meta.size;
    snprintf(s->source_path, sizeof(s->source_path), "%s", filename);
    s->have_source = true;
    s->has_video = meta.has_video;
    s->has_audio = meta.has_audio;
    s->video_stream_index = meta.video_index;
    s->audio_stream_index = meta.audio_index;
    s->video_width = meta.width;
    s->video_height = meta.height;
    s->video_aspect = meta.aspect > 0.0f ? meta.aspect : 1.0f;
    s->audio_sample_rate = meta.sample_rate;
    s->audio_channels = meta.channels;
    s->audio_frame_size = meta.audio_frame_size;
    s->duration_ms = meta.duration_ms;
    s->start_time_ms = meta.start_time_ms;
    s->video_start_ms = meta.video_start_ms;
    s->audio_start_ms = meta.audio_start_ms;
    s->ended = false;
    pthread_mutex_unlock(&player->lock);

    fprintf(stderr,
            "SceAvPlayer: add source '%s' (%zu bytes, %ux%u, %.0f ms, video %d audio %d)\n",
            filename, size, meta.width, meta.height, (double)meta.duration_ms, meta.has_video,
            meta.has_audio);

    player_fire_event(player, 5); /* buffering */
    player_fire_event(player, 2); /* ready */
    if (s->auto_start)
        player_start_internal(player);
    return 0;
}

EXPORT(SceAvPlayer, 0x2ACB4217, int, sceAvPlayerStart, SceAvPlayerHandle handle)
{
    AvPlayer *player = player_get(handle);

    if (!player)
        return SCE_AVPLAYER_ERROR_INVALID_PARAM;
    return player_start_internal(player);
}

EXPORT(SceAvPlayer, 0xBD35E360, int, sceAvPlayerStop, SceAvPlayerHandle handle)
{
    AvPlayer *player = player_get(handle);
    uint64_t now;

    if (!player)
        return SCE_AVPLAYER_ERROR_INVALID_PARAM;

    now = host_monotonic_ns();
    pthread_mutex_lock(&player->lock);
    if (player->s.active && !player->s.paused)
        player->s.clock_base_ms = clock_ms_locked(&player->s, now);
    player->s.active = false;
    player->s.paused = false;
    pthread_mutex_unlock(&player->lock);

    player_worker_stop(player);
    player_fire_event(player, 1); /* stop */
    return 0;
}

EXPORT(SceAvPlayer, 0x34FD744B, int, sceAvPlayerPause, SceAvPlayerHandle handle)
{
    AvPlayer *player = player_get(handle);
    uint64_t now;

    if (!player)
        return SCE_AVPLAYER_ERROR_INVALID_PARAM;

    now = host_monotonic_ns();
    pthread_mutex_lock(&player->lock);
    if (player->s.active && !player->s.paused) {
        player->s.clock_base_ms = clock_ms_locked(&player->s, now);
        player->s.resume_ns = now;
        player->s.paused = true;
    }
    pthread_cond_broadcast(&player->cond);
    pthread_mutex_unlock(&player->lock);
    player_fire_event(player, 4); /* pause */
    return 0;
}

EXPORT(SceAvPlayer, 0x11FF162D, int, sceAvPlayerResume, SceAvPlayerHandle handle)
{
    AvPlayer *player = player_get(handle);

    if (!player)
        return SCE_AVPLAYER_ERROR_INVALID_PARAM;

    pthread_mutex_lock(&player->lock);
    if (player->s.paused) {
        player->s.resume_ns = host_monotonic_ns();
        player->s.paused = false;
        player->s.active = true;
    }
    pthread_cond_broadcast(&player->cond);
    pthread_mutex_unlock(&player->lock);
    player_fire_event(player, 3); /* play */
    return 0;
}

EXPORT(SceAvPlayer, 0xEC103ADF, int, sceAvPlayerSetLooping, SceAvPlayerHandle handle,
       SceBool looping)
{
    AvPlayer *player = player_get(handle);

    if (!player)
        return SCE_AVPLAYER_ERROR_INVALID_PARAM;

    pthread_mutex_lock(&player->lock);
    player->s.looping = looping != SCE_FALSE;
    pthread_mutex_unlock(&player->lock);
    return 0;
}

EXPORT(SceAvPlayer, 0x2E4FF35F, SceBool, sceAvPlayerIsActive, SceAvPlayerHandle handle)
{
    AvPlayer *player = player_get(handle);
    uint64_t now;
    int event;
    SceBool result;

    if (!player)
        return SCE_FALSE;

    now = host_monotonic_ns();
    pthread_mutex_lock(&player->lock);
    event = player_update_locked(player, now);
    result = player->s.active && !player->s.paused ? SCE_TRUE : SCE_FALSE;
    pthread_mutex_unlock(&player->lock);
    if (event)
        player_fire_event(player, event);
    return result;
}

EXPORT(SceAvPlayer, 0x804DCECD, uint64_t, sceAvPlayerCurrentTime, SceAvPlayerHandle handle)
{
    AvPlayer *player = player_get(handle);
    uint64_t now;
    uint64_t ms;
    int event;

    if (!player)
        return 0;

    now = host_monotonic_ns();
    pthread_mutex_lock(&player->lock);
    event = player_update_locked(player, now);
    ms = clock_ms_locked(&player->s, now);
    if (player->s.looping && player->s.duration_ms)
        ms %= player->s.duration_ms;
    pthread_mutex_unlock(&player->lock);
    if (event)
        player_fire_event(player, event);
    return ms;
}

EXPORT(SceAvPlayer, 0x5B7DB4BC, int, sceAvPlayerJumpToTime, SceAvPlayerHandle handle,
       uint64_t offset)
{
    AvPlayer *player = player_get(handle);
    uint64_t now;

    if (!player)
        return SCE_AVPLAYER_ERROR_INVALID_PARAM;

    now = host_monotonic_ns();
    pthread_mutex_lock(&player->lock);
    player->s.clock_base_ms = offset;
    if (player->s.active && !player->s.paused)
        player->s.resume_ns = now;
    if (player->s.worker_running && player->s.have_source) {
        player->s.seek_target_ms = (int64_t)offset;
        player->s.seek_pending = true;
        clear_queues_locked(player);
        pthread_cond_broadcast(&player->cond);
    }
    pthread_mutex_unlock(&player->lock);
    return 0;
}

EXPORT(SceAvPlayer, 0x86E0CF55, int, sceAvPlayerSetTrickSpeed, SceAvPlayerHandle handle,
       int speed)
{
    AvPlayer *player = player_get(handle);
    uint64_t now;

    if (!player)
        return SCE_AVPLAYER_ERROR_INVALID_PARAM;

    now = host_monotonic_ns();
    pthread_mutex_lock(&player->lock);
    if (player->s.active && !player->s.paused)
        player->s.clock_base_ms = clock_ms_locked(&player->s, now);
    player->s.resume_ns = now;
    player->s.trick_speed = speed;
    pthread_mutex_unlock(&player->lock);
    return 0;
}

EXPORT(SceAvPlayer, 0x2CD86FD6, int, sceAvPlayerStreamCount, SceAvPlayerHandle handle)
{
    return player_get(handle) ? 2 : SCE_AVPLAYER_ERROR_INVALID_PARAM;
}

EXPORT(SceAvPlayer, 0x34E2D370, int, sceAvPlayerGetStreamInfo, SceAvPlayerHandle handle,
       uint32_t id, SceAvPlayerStreamInfo *info)
{
    AvPlayer *player = player_get(handle);
    AvPlayerState *s;

    if (!player || !info || id > 1)
        return SCE_AVPLAYER_ERROR_INVALID_PARAM;

    s = &player->s;
    memset(info, 0, sizeof(*info));
    if (id == 0) {
        info->type = SCE_AVPLAYER_VIDEO;
        info->details.video.width = s->have_source ? s->video_width : AVPLAYER_DEFAULT_WIDTH;
        info->details.video.height = s->have_source ? s->video_height : AVPLAYER_DEFAULT_HEIGHT;
        info->details.video.aspectRatio =
            s->have_source ? s->video_aspect
                           : (float)AVPLAYER_DEFAULT_WIDTH / (float)AVPLAYER_DEFAULT_HEIGHT;
        info->details.video.languageCode = AVPLAYER_LANGUAGE_ENG;
    } else {
        info->type = SCE_AVPLAYER_AUDIO;
        info->details.audio.channelCount =
            (uint16_t)(s->have_source ? s->audio_channels : 2);
        info->details.audio.sampleRate =
            s->have_source ? s->audio_sample_rate : AVPLAYER_DEFAULT_RATE;
        info->details.audio.size = s->have_source ? s->audio_frame_size : 4096;
        info->details.audio.languageCode = AVPLAYER_LANGUAGE_ENG;
    }
    info->duration = s->have_source ? s->duration_ms : 0;
    info->startTime = s->have_source ? s->start_time_ms : 0;
    return 0;
}

EXPORT(SceAvPlayer, 0x70127AB8, int, sceAvPlayerEnableStream, SceAvPlayerHandle handle,
       uint32_t stream_no)
{
    AvPlayer *player = player_get(handle);

    if (!player || stream_no > 1)
        return SCE_AVPLAYER_ERROR_INVALID_PARAM;
    pthread_mutex_lock(&player->lock);
    if (stream_no == 0)
        player->s.video_enabled = true;
    else
        player->s.audio_enabled = true;
    pthread_cond_broadcast(&player->cond);
    pthread_mutex_unlock(&player->lock);
    return 0;
}

EXPORT(SceAvPlayer, 0x15365ECE, int, sceAvPlayerDisableStream, SceAvPlayerHandle handle,
       uint32_t stream_no)
{
    AvPlayer *player = player_get(handle);
    AvPlayerState *s;

    if (!player || stream_no > 1)
        return SCE_AVPLAYER_ERROR_INVALID_PARAM;
    pthread_mutex_lock(&player->lock);
    s = &player->s;
    if (stream_no == 0) {
        s->video_enabled = false;
        while (s->video_q_count > 0) {
            video_item_free(&s->video_q[s->video_q_head]);
            s->video_q_head = (s->video_q_head + 1) % AVPLAYER_VIDEO_QUEUE;
            s->video_q_count--;
        }
        s->video_q_head = s->video_q_tail = 0;
    } else {
        s->audio_enabled = false;
        while (s->audio_q_count > 0) {
            audio_item_free(&s->audio_q[s->audio_q_head]);
            s->audio_q_head = (s->audio_q_head + 1) % AVPLAYER_AUDIO_QUEUE;
            s->audio_q_count--;
        }
        s->audio_q_head = s->audio_q_tail = 0;
    }
    pthread_cond_broadcast(&player->cond);
    pthread_mutex_unlock(&player->lock);
    return 0;
}

EXPORT(SceAvPlayer, 0x8BC3221B, SceBool, sceAvPlayerGetVideoData, SceAvPlayerHandle handle,
       SceAvPlayerFrameInfo *info)
{
    AvPlayer *player = player_get(handle);
    AvPlayerState *s;
    uint64_t now;
    uint64_t clock;
    VideoItem item;
    int event;

    if (!player || !info)
        return SCE_FALSE;
    s = &player->s;
    now = host_monotonic_ns();

    pthread_mutex_lock(&player->lock);
    event = player_update_locked(player, now);
    if (event) {
        pthread_mutex_unlock(&player->lock);
        player_fire_event(player, event);
        return SCE_FALSE;
    }
    if (!s->active || s->paused || !s->video_enabled || !s->have_source || !s->has_video ||
        s->seek_pending || s->video_q_count == 0) {
        pthread_mutex_unlock(&player->lock);
        return SCE_FALSE;
    }
    clock = clock_ms_locked(s, now);
    if ((int64_t)clock + AVPLAYER_VIDEO_LEAD_MS < s->video_q[s->video_q_head].pts_ms) {
        pthread_mutex_unlock(&player->lock);
        return SCE_FALSE;
    }
    if (!ensure_video_ring_locked(player, s->video_q[s->video_q_head].width,
                                  s->video_q[s->video_q_head].height)) {
        pthread_mutex_unlock(&player->lock);
        return SCE_FALSE;
    }

    item = s->video_q[s->video_q_head];
    s->video_q[s->video_q_head].data = NULL;
    video_item_free(&s->video_q[s->video_q_head]);
    s->video_q_head = (s->video_q_head + 1) % AVPLAYER_VIDEO_QUEUE;
    s->video_q_count--;

    {
        AvRingBuffer *ring = &s->video_ring[s->video_ring_index];
        uint8_t *dst = ring->ptr;

        if (item.size > ring->size) {
            video_item_free(&item);
            pthread_cond_broadcast(&player->cond);
            pthread_mutex_unlock(&player->lock);
            return SCE_FALSE;
        }
        memcpy(dst, item.data, item.size);
        memset(info, 0, sizeof(*info));
        info->pData = dst;
        info->timeStamp = item.pts_ms > 0 ? (uint64_t)item.pts_ms : 0;
        info->details.video.width = (uint32_t)item.width;
        info->details.video.height = (uint32_t)item.height;
        info->details.video.aspectRatio =
            (float)item.width / (float)item.height;
        info->details.video.languageCode = AVPLAYER_LANGUAGE_ENG;
        s->video_ring_index = (s->video_ring_index + 1) % s->video_ring_count;
        video_item_free(&item);
    }
    pthread_cond_broadcast(&player->cond);
    pthread_mutex_unlock(&player->lock);
    return SCE_TRUE;
}

EXPORT(SceAvPlayer, 0x22986CD1, SceBool, sceAvPlayerGetVideoDataEx, SceAvPlayerHandle handle,
       SceAvPlayerFrameInfo *info)
{
    return sceAvPlayerGetVideoData(handle, info);
}

EXPORT(SceAvPlayer, 0xA10FC252, SceBool, sceAvPlayerGetAudioData, SceAvPlayerHandle handle,
       SceAvPlayerFrameInfo *info)
{
    AvPlayer *player = player_get(handle);
    AvPlayerState *s;
    uint64_t now;
    uint64_t clock;
    AudioItem item;
    int event;

    if (!player || !info)
        return SCE_FALSE;
    s = &player->s;
    now = host_monotonic_ns();

    pthread_mutex_lock(&player->lock);
    event = player_update_locked(player, now);
    if (event) {
        pthread_mutex_unlock(&player->lock);
        player_fire_event(player, event);
        return SCE_FALSE;
    }
    if (!s->active || s->paused || !s->audio_enabled || !s->have_source || !s->has_audio ||
        s->seek_pending || s->audio_q_count == 0) {
        pthread_mutex_unlock(&player->lock);
        return SCE_FALSE;
    }
    clock = clock_ms_locked(s, now);
    if ((int64_t)clock + AVPLAYER_AUDIO_LEAD_MS < s->audio_q[s->audio_q_head].pts_ms) {
        pthread_mutex_unlock(&player->lock);
        return SCE_FALSE;
    }
    if (!ensure_audio_ring_locked(player, s->audio_q[s->audio_q_head].size)) {
        pthread_mutex_unlock(&player->lock);
        return SCE_FALSE;
    }

    item = s->audio_q[s->audio_q_head];
    s->audio_q[s->audio_q_head].data = NULL;
    audio_item_free(&s->audio_q[s->audio_q_head]);
    s->audio_q_head = (s->audio_q_head + 1) % AVPLAYER_AUDIO_QUEUE;
    s->audio_q_count--;

    {
        AvRingBuffer *ring = &s->audio_ring[s->audio_ring_index];
        uint8_t *dst = ring->ptr;

        if (item.size > ring->size) {
            audio_item_free(&item);
            pthread_cond_broadcast(&player->cond);
            pthread_mutex_unlock(&player->lock);
            return SCE_FALSE;
        }
        memcpy(dst, item.data, item.size);
        memset(info, 0, sizeof(*info));
        info->pData = dst;
        info->timeStamp = item.pts_ms > 0 ? (uint64_t)item.pts_ms : 0;
        info->details.audio.channelCount = item.channels;
        info->details.audio.sampleRate = item.sample_rate;
        info->details.audio.size = item.size;
        info->details.audio.languageCode = AVPLAYER_LANGUAGE_ENG;
        s->audio_ring_index = (s->audio_ring_index + 1) % s->audio_ring_count;
        audio_item_free(&item);
    }
    pthread_cond_broadcast(&player->cond);
    pthread_mutex_unlock(&player->lock);
    return SCE_TRUE;
}

EXPORT(SceAvPlayer, 0x7AA29B2D, int, sceAvPlayerClose, SceAvPlayerHandle handle)
{
    AvPlayer *player = player_get(handle);

    if (!player)
        return SCE_AVPLAYER_ERROR_INVALID_PARAM;

    player_worker_stop(player);
    pthread_mutex_lock(&player->lock);
    clear_queues_locked(player);
    free_video_ring_locked(player);
    free_audio_ring_locked(player);
    free_source_bytes(&player->s);
    memset(&player->s, 0, sizeof(player->s));
    pthread_mutex_unlock(&player->lock);
    player->used = false;
    return 0;
}

DECLARE_LIBRARY(SceAvPlayer, 0xFA10CE65);
