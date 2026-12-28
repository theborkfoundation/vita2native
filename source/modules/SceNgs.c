/*
 * SceNgs: the Next Generation Sound library.
 *
 * NGS is a full synthesis graph (systems, racks, voices, modules, patches).
 * This host has no shell audio stack and the public graph layouts are not in
 * vita-headers, so the graph is bookkeeping: handles are opaque encoded
 * values, the object table tracks lifetimes and routing, every lifecycle call
 * succeeds, and rendering is silent. Titles that only need NGS to initialise
 * and drive their mixer keep running; SceAudioOut still plays whatever the
 * title mixes itself.
 *
 * Handle encoding: 0x4e470000 | slot << 4 | kind. The guest treats handles as
 * opaque pointers and never dereferences them.
 */

#include "ngs_types.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "module.h"
#include "modules/SceNgs_render.h"
#include "settings.h"

#define NGS_MAX_OBJECTS      1024
#define NGS_HANDLE_BASE      0x4e470000u
#define NGS_HANDLE_KIND_MASK 0x0000000fu
#define NGS_HANDLE_SLOT_MASK 0x000003ffu
#define NGS_LOCK_SIZE        0x1000
#define VOICE_DEF_BASE       0x4e471000u

enum {
    NGS_KIND_NONE = 0,
    NGS_KIND_SYSTEM = 1,
    NGS_KIND_RACK = 2,
    NGS_KIND_VOICE = 3,
    NGS_KIND_PATCH = 4,
};

typedef struct {
    uint8_t kind;
    uint8_t used;
    uint8_t initialized;
    uint8_t playing;
    uint8_t paused;
    uint8_t keyed_off;
    uint8_t bypassed;
    uint8_t channels;

    uint32_t parent; /* system for a rack, rack for a voice */
    uint32_t index;  /* voice index inside its rack */
    uint32_t voice_count;
    int32_t patches_per_output;

    const void *definition;
    void *user_data;
    void *callback; /* rack-release or params-error callback */
    void *callback_user_data;
    void *module_callback;
    void *module_callback_user;
    void *finished_callback;
    void *finished_user;

    void *locked_params;
    void *params_shadow;
    uint32_t locked_module;
    uint8_t lock_active;

    uint32_t source; /* patch endpoints */
    uint32_t dest;
    int32_t output_index;
    int32_t sub_index;
    int32_t input_index;
    float matrix[SCE_NGS_MAX_SYSTEM_CHANNELS][SCE_NGS_MAX_SYSTEM_CHANNELS];
} NgsObject;

static NgsObject g_objects[NGS_MAX_OBJECTS];
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;

static int ngs_trace_enabled(void)
{
    static int enabled = -1;

    if (enabled < 0)
        enabled = vita2native_env_flag("VITA2NATIVE_DEBUG_NGS");
    return enabled;
}

#define NGS_TRACE(...)                                                                             \
    do {                                                                                           \
        if (ngs_trace_enabled())                                                                   \
            fprintf(stderr, "SceNgs: " __VA_ARGS__);                                               \
    } while (0)

#define NGS_ENTER() pthread_mutex_lock(&g_lock)

#define NGS_LEAVE(value)                                                                           \
    do {                                                                                           \
        pthread_mutex_unlock(&g_lock);                                                             \
        return (value);                                                                            \
    } while (0)

static uint32_t ngs_handle(uint32_t slot, int kind)
{
    return NGS_HANDLE_BASE | (slot << 4) | (uint32_t)kind;
}

static NgsObject *ngs_lookup(uint32_t handle, int kind)
{
    uint32_t slot;

    if ((handle & 0xffff0000u) != NGS_HANDLE_BASE)
        return NULL;
    if ((handle & NGS_HANDLE_KIND_MASK) != (uint32_t)kind)
        return NULL;

    slot = (handle >> 4) & NGS_HANDLE_SLOT_MASK;
    if (!g_objects[slot].used || g_objects[slot].kind != kind)
        return NULL;

    return &g_objects[slot];
}


static uint32_t ngs_alloc(int kind)
{
    for (uint32_t i = 0; i < NGS_MAX_OBJECTS; i++) {
        if (!g_objects[i].used) {
            memset(&g_objects[i], 0, sizeof(g_objects[i]));
            g_objects[i].used = 1;
            g_objects[i].kind = (uint8_t)kind;
            return ngs_handle(i, kind);
        }
    }

    return 0;
}

static void ngs_free(uint32_t handle, int kind)
{
    NgsObject *object = ngs_lookup(handle, kind);

    if (!object)
        return;

    free(object->locked_params);
    free(object->params_shadow);
    object->locked_params = NULL;
    object->params_shadow = NULL;
    if (kind == NGS_KIND_VOICE)
        ngs_render_voice_remove(handle);
    memset(object, 0, sizeof(*object));
}

static uint32_t ngs_voice_system(uint32_t voice_handle)
{
    NgsObject *voice = ngs_lookup(voice_handle, NGS_KIND_VOICE);
    NgsObject *rack;

    if (!voice)
        return 0;

    rack = ngs_lookup(voice->parent, NGS_KIND_RACK);
    return rack ? rack->parent : 0;
}

static int ngs_voice_in_rack(uint32_t voice_handle, uint32_t rack_handle)
{
    NgsObject *voice = ngs_lookup(voice_handle, NGS_KIND_VOICE);

    return voice && voice->parent == rack_handle;
}

static void ngs_release_rack_locked(uint32_t rack_handle)
{
    /* Patches go first: their endpoints are about to disappear. */
    for (uint32_t i = 0; i < NGS_MAX_OBJECTS; i++) {
        NgsObject *object = &g_objects[i];

        if (!object->used || object->kind != NGS_KIND_PATCH)
            continue;
        if (ngs_voice_in_rack(object->source, rack_handle) ||
            ngs_voice_in_rack(object->dest, rack_handle))
            ngs_free(ngs_handle(i, NGS_KIND_PATCH), NGS_KIND_PATCH);
    }

    for (uint32_t i = 0; i < NGS_MAX_OBJECTS; i++) {
        NgsObject *object = &g_objects[i];

        if (object->used && object->kind == NGS_KIND_VOICE && object->parent == rack_handle)
            ngs_free(ngs_handle(i, NGS_KIND_VOICE), NGS_KIND_VOICE);
    }

    ngs_free(rack_handle, NGS_KIND_RACK);
}

static void ngs_release_system_locked(uint32_t system_handle)
{
    for (uint32_t i = 0; i < NGS_MAX_OBJECTS; i++) {
        NgsObject *object = &g_objects[i];

        if (object->used && object->kind == NGS_KIND_RACK && object->parent == system_handle)
            ngs_release_rack_locked(ngs_handle(i, NGS_KIND_RACK));
    }

    ngs_free(system_handle, NGS_KIND_SYSTEM);
}

/* ------------------------------------------------------------------------- */
/* ATRAC9 helpers                                                            */
/* ------------------------------------------------------------------------- */

EXPORT(SceNgs, 0x2A9FA501, int32_t, sceNgsAT9GetSectionDetails, int32_t samples_start,
       int32_t num_samples, int32_t config_data, SceNgsAT9SkipBufferInfo *info)
{
    int32_t sample_rate_index;
    int32_t frame_bytes;
    int32_t samples_per_frame;
    uint32_t start;
    int32_t super_frame;

    if (!info)
        return SCE_NGS_ERROR_INVALID_PARAM;

    memset(info, 0, sizeof(*info));

    if ((config_data & 0xff) != 0xfe || num_samples < 0)
        return SCE_NGS_ERROR;

    sample_rate_index = (config_data >> 12) & 0xf;
    if (sample_rate_index == 1)
        samples_per_frame = 64;
    else if (sample_rate_index == 4)
        samples_per_frame = 128;
    else if (sample_rate_index == 7)
        samples_per_frame = 256;
    else
        return SCE_NGS_ERROR;

    frame_bytes = (int32_t)(((((uint32_t)config_data & 0xff0000u) >> 16) << 3) |
                             (((uint32_t)config_data & (7u << 29)) >> 29)) +
                  1;
    super_frame = (config_data & (3 << 27)) != 0;

    start = (uint32_t)samples_start;
    if (start & 0x80000000u) {
        /* Decoder preroll requested by SDK 3.36 and newer. */
        start &= ~0x80000000u;
        start = start > (uint32_t)samples_per_frame ? start - (uint32_t)samples_per_frame : 0;
    }

    info->is_super_packet = super_frame;

    if (super_frame) {
        int64_t superframe_bytes = (int64_t)frame_bytes * 4;
        int64_t superframe_samples = (int64_t)samples_per_frame * 4;
        int64_t sample_offset;
        int64_t sample_skip;
        int64_t sf_offset;
        int64_t total_sf;

        start += (uint32_t)samples_per_frame;
        sf_offset = start / superframe_samples;
        sample_offset = sf_offset * superframe_samples;
        sample_skip = (int64_t)start - sample_offset;

        info->start_byte_offset = (int32_t)(sf_offset * superframe_bytes);
        info->start_skip = (int16_t)sample_skip;

        total_sf = ((int64_t)start + num_samples + superframe_samples - 1) / superframe_samples;
        info->num_bytes = (int32_t)((total_sf - sf_offset) * superframe_bytes);
        info->end_skip = (int16_t)(total_sf * superframe_samples - ((int64_t)start + num_samples));

        if (sample_skip < samples_per_frame && sf_offset > 0) {
            /* Include the previous superframe so the decoder can preroll. */
            info->start_byte_offset -= (int32_t)superframe_bytes;
            info->start_skip = (int16_t)(sample_skip + superframe_samples);
            info->num_bytes += (int32_t)superframe_bytes;
        }
    } else {
        int64_t frame_offset = start / samples_per_frame;
        int64_t sample_offset = frame_offset * samples_per_frame;
        int64_t start_skip = ((int64_t)start + samples_per_frame) - sample_offset;
        int64_t total_frames;

        info->start_byte_offset = (int32_t)(frame_offset * frame_bytes);
        info->start_skip = (int16_t)start_skip;

        total_frames = (start_skip + num_samples + samples_per_frame - 1) / samples_per_frame;
        info->num_bytes = (int32_t)(total_frames * frame_bytes);
        info->end_skip = (int16_t)(total_frames * samples_per_frame - (start_skip + num_samples));
    }

    return 0;
}

/* ------------------------------------------------------------------------- */
/* Module presets                                                            */
/* ------------------------------------------------------------------------- */

EXPORT(SceNgs, 0x5C71FE09, int32_t, sceNgsModuleGetNumPresets, SceNgsHSynSystem system,
       SceNgsModuleID module_id, uint32_t *num_presets)
{
    NGS_ENTER();

    if (!ngs_lookup(system, NGS_KIND_SYSTEM))
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_HANDLE);
    if (!num_presets)
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_PARAM);

    (void)module_id;
    *num_presets = 0;
    NGS_LEAVE(0);
}

EXPORT(SceNgs, 0xC58298A7, int32_t, sceNgsModuleGetPreset, SceNgsHSynSystem system,
       SceNgsModuleID module_id, uint32_t preset_index, SceNgsBufferInfo *params_buffer)
{
    NGS_ENTER();

    if (!ngs_lookup(system, NGS_KIND_SYSTEM))
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_HANDLE);
    if (!params_buffer)
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_PARAM);

    (void)module_id;
    (void)preset_index;
    (void)params_buffer;

    /* No built-in presets are advertised, so there is nothing to copy. */
    NGS_LEAVE(0);
}

/* ------------------------------------------------------------------------- */
/* Patches                                                                   */
/* ------------------------------------------------------------------------- */

EXPORT(SceNgs, 0xD668B49C, int32_t, sceNgsPatchCreateRouting,
       const SceNgsPatchSetupInfo *patch_info, SceNgsHPatch *patch_handle)
{
    NgsObject *source;
    NgsObject *dest;
    uint32_t source_system;
    uint32_t dest_system;
    uint32_t handle;
    int32_t sub_index;

    NGS_ENTER();

    if (!patch_info || !patch_handle)
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_PARAM);

    source = ngs_lookup(patch_info->source_voice, NGS_KIND_VOICE);
    dest = ngs_lookup(patch_info->destination_voice, NGS_KIND_VOICE);
    if (!source || !dest)
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_HANDLE);

    source_system = ngs_voice_system(patch_info->source_voice);
    dest_system = ngs_voice_system(patch_info->destination_voice);
    if (!source_system || source_system != dest_system)
        NGS_LEAVE(SCE_NGS_ERROR_SYSTEM_MISMATCH);

    if (patch_info->source_output_index < 0 || patch_info->destination_input_index < 0)
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_PARAM);

    sub_index = patch_info->source_output_sub_index;
    if (sub_index < 0) {
        for (sub_index = 0; sub_index < 64; sub_index++) {
            int used = 0;

            for (uint32_t i = 0; i < NGS_MAX_OBJECTS; i++) {
                NgsObject *object = &g_objects[i];

                if (object->used && object->kind == NGS_KIND_PATCH &&
                    object->source == patch_info->source_voice &&
                    object->output_index == patch_info->source_output_index &&
                    object->sub_index == sub_index) {
                    used = 1;
                    break;
                }
            }
            if (!used)
                break;
        }
    }

    if (sub_index < 0 || sub_index >= 64)
        NGS_LEAVE(SCE_NGS_ERROR_PATCH_NOT_AVAIL);

    handle = ngs_alloc(NGS_KIND_PATCH);
    if (!handle)
        NGS_LEAVE(SCE_NGS_ERROR_OUT_OF_ASSETS);

    {
        NgsObject *patch = ngs_lookup(handle, NGS_KIND_PATCH);

        patch->source = patch_info->source_voice;
        patch->dest = patch_info->destination_voice;
        patch->output_index = patch_info->source_output_index;
        patch->sub_index = sub_index;
        patch->input_index = patch_info->destination_input_index;
    }

    *patch_handle = handle;
    ngs_render_patch_add(handle, patch_info->source_voice, patch_info->destination_voice,
                         patch_info->source_output_index, sub_index,
                         patch_info->destination_input_index);
    NGS_TRACE("patch create %u: voice %u out %d/%d -> voice %u in %d\n", handle,
              patch_info->source_voice, patch_info->source_output_index,
              patch_info->source_output_sub_index, patch_info->destination_voice,
              patch_info->destination_input_index);
    NGS_LEAVE(0);
}

EXPORT(SceNgs, 0x98703DBC, int32_t, sceNgsPatchGetInfo, SceNgsHPatch patch_handle,
       SceNgsPatchRouteInfo *route_info, SceNgsPatchSetupInfo *setup)
{
    NgsObject *patch;
    NgsObject *source;
    NgsObject *dest;

    NGS_ENTER();

    patch = ngs_lookup(patch_handle, NGS_KIND_PATCH);
    if (!patch)
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_HANDLE);

    source = ngs_lookup(patch->source, NGS_KIND_VOICE);
    dest = ngs_lookup(patch->dest, NGS_KIND_VOICE);

    if (route_info) {
        memset(route_info, 0, sizeof(*route_info));
        route_info->output_channels = source ? source->channels : 2;
        route_info->input_channels = dest ? dest->channels : 2;
        memcpy(route_info->volume_matrix.matrix, patch->matrix, sizeof(patch->matrix));
    }

    if (setup) {
        memset(setup, 0, sizeof(*setup));
        setup->source_voice = patch->source;
        setup->source_output_index = patch->output_index;
        setup->source_output_sub_index = patch->sub_index;
        setup->destination_voice = patch->dest;
        setup->destination_input_index = patch->input_index;
    }

    NGS_LEAVE(0);
}

EXPORT(SceNgs, 0xD0C9AE5A, int32_t, sceNgsPatchRemoveRouting, SceNgsHPatch patch_handle)
{
    NGS_ENTER();

    if (!ngs_lookup(patch_handle, NGS_KIND_PATCH))
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_HANDLE);

    ngs_render_patch_remove(patch_handle);
    ngs_free(patch_handle, NGS_KIND_PATCH);
    NGS_LEAVE(0);
}

/* ------------------------------------------------------------------------- */
/* Racks                                                                     */
/* ------------------------------------------------------------------------- */

EXPORT(SceNgs, 0x477318C0, int32_t, sceNgsRackGetRequiredMemorySize, SceNgsHSynSystem system,
       const SceNgsRackDescription *description, uint32_t *size)
{
    int32_t voices;

    NGS_ENTER();

    if (!ngs_lookup(system, NGS_KIND_SYSTEM))
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_HANDLE);
    if (!description || !size || description->voice_count <= 0)
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_PARAM);

    voices = description->voice_count;
    if (voices > 256)
        voices = 256;

    *size = (uint32_t)(0x400 + voices * 0x200 + 0xf) & ~0xfu;
    NGS_TRACE("rack required size: def %p voices %d channels %d patches/in %d patches/out %d -> %u\n",
              (void *)description->voice_definition, description->voice_count,
              description->channels_per_voice, description->max_patches_per_input,
              description->patches_per_output, *size);
    NGS_LEAVE(0);
}

EXPORT(SceNgs, 0x0A92E4EC, int32_t, sceNgsRackInit, SceNgsHSynSystem system,
       const SceNgsBufferInfo *info, const SceNgsRackDescription *description,
       SceNgsHRack *rack_handle)
{
    uint32_t rack;
    uint32_t voices;
    NgsObject *object;

    NGS_ENTER();

    if (!ngs_lookup(system, NGS_KIND_SYSTEM))
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_HANDLE);
    if (!description || !rack_handle || description->voice_count <= 0)
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_PARAM);
    if (description->channels_per_voice != 1 && description->channels_per_voice != 2)
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_PARAM);

    (void)info;

    voices = (uint32_t)description->voice_count;
    if (voices > 256)
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_PARAM);

    NGS_TRACE("rack init system %u def %p mem %p/%u voices %d channels %d patches/in %d patches/out %d\n",
              system, (void *)description->voice_definition, info ? info->data : NULL,
              info ? info->size : 0, description->voice_count, description->channels_per_voice,
              description->max_patches_per_input, description->patches_per_output);

    rack = ngs_alloc(NGS_KIND_RACK);
    if (!rack)
        NGS_LEAVE(SCE_NGS_ERROR_OUT_OF_ASSETS);

    object = ngs_lookup(rack, NGS_KIND_RACK);
    object->parent = system;
    object->voice_count = voices;
    object->channels = (uint8_t)description->channels_per_voice;
    object->patches_per_output = description->patches_per_output;
    object->definition = description->voice_definition;
    object->user_data = description->user_data;

    for (uint32_t i = 0; i < voices; i++) {
        uint32_t voice = ngs_alloc(NGS_KIND_VOICE);
        NgsObject *voice_object;

        if (!voice) {
            ngs_release_rack_locked(rack);
            NGS_LEAVE(SCE_NGS_ERROR_OUT_OF_ASSETS);
        }

        voice_object = ngs_lookup(voice, NGS_KIND_VOICE);
        voice_object->parent = rack;
        voice_object->index = i;
        voice_object->channels = (uint8_t)description->channels_per_voice;
        voice_object->patches_per_output = description->patches_per_output;
        voice_object->definition = description->voice_definition;
        {
            int buss = (int)((uintptr_t)description->voice_definition - VOICE_DEF_BASE);

            if (buss < 0 || buss >= NGS_BUSS_NORMAL_PLAYER + 1)
                buss = NGS_BUSS_SIMPLE;
            ngs_render_voice_add(voice, rack, buss, description->channels_per_voice);
        }
        NGS_TRACE("  rack voice %u index %u -> %u\n", rack, i, voice);
    }

    *rack_handle = rack;
    NGS_LEAVE(0);
}

EXPORT(SceNgs, 0xFE1A98E9, int32_t, sceNgsRackGetVoiceHandle, SceNgsHRack rack_handle,
       uint32_t index, SceNgsHVoice *voice_handle)
{
    NgsObject *rack;

    NGS_ENTER();

    rack = ngs_lookup(rack_handle, NGS_KIND_RACK);
    if (!rack)
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_HANDLE);
    if (!voice_handle)
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_PARAM);
    if (index >= rack->voice_count)
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_PARAM);

    for (uint32_t i = 0; i < NGS_MAX_OBJECTS; i++) {
        NgsObject *object = &g_objects[i];

        if (object->used && object->kind == NGS_KIND_VOICE && object->parent == rack_handle &&
            object->index == index) {
            *voice_handle = ngs_handle(i, NGS_KIND_VOICE);
            NGS_TRACE("rack get voice %u index %u -> %u\n", rack_handle, index, *voice_handle);
            NGS_LEAVE(0);
        }
    }

    NGS_LEAVE(SCE_NGS_ERROR_INVALID_HANDLE);
}

EXPORT(SceNgs, 0xDD5CA10B, int32_t, sceNgsRackRelease, SceNgsHRack rack_handle,
       SceNgsRackReleaseCallbackFunc callback)
{
    NGS_ENTER();

    if (!ngs_lookup(rack_handle, NGS_KIND_RACK))
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_HANDLE);

    (void)callback;

    ngs_release_rack_locked(rack_handle);
    NGS_LEAVE(0);
}

EXPORT(SceNgs, 0x534B6E3F, int32_t, sceNgsRackSetParamErrorCallback, SceNgsHRack rack_handle,
       SceNgsParamsErrorCallbackFunc callback)
{
    NgsObject *rack;

    NGS_ENTER();

    rack = ngs_lookup(rack_handle, NGS_KIND_RACK);
    if (!rack)
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_HANDLE);

    rack->callback = (void *)callback;
    NGS_LEAVE(0);
}

/* ------------------------------------------------------------------------- */
/* Systems                                                                   */
/* ------------------------------------------------------------------------- */

/*
 * The system memspace holds the system object only: racks and voices get their
 * own blocks through sceNgsRackGetRequiredMemorySize, which is what firmware's
 * sizes reflect (Vita3K returns sizeof(System) here, independent of the
 * parameters). Titles sanity-check this number, so scaling it by max_racks and
 * max_voices is wrong: Muramasa Rebirth rejects anything above 0x1FF0
 * (its audio setup returns an error if `size + 0x10 > 0x2000`) and then never
 * performs NGS init at all.
 */
EXPORT(SceNgs, 0x6CE8B36F, int32_t, sceNgsSystemGetRequiredMemorySize,
       const SceNgsSystemInitParams *params, uint32_t *size)
{
    const uint32_t system_size = 0x1000;

    if (!params || !size)
        return SCE_NGS_ERROR_INVALID_PARAM;

    *size = system_size;
    NGS_TRACE("system required size: racks %d voices %d granularity %d rate %d -> %u\n",
              params->max_racks, params->max_voices, params->granularity, params->sample_rate,
              *size);
    return 0;
}

EXPORT(SceNgs, 0xED14CF4A, int32_t, sceNgsSystemInit, void *memspace, uint32_t memspace_size,
       const SceNgsSystemInitParams *params, SceNgsHSynSystem *system)
{
    uint32_t handle;

    NGS_ENTER();

    if (!memspace || !system || !params)
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_PARAM);
    if (params->max_racks <= 0 || params->max_voices <= 0)
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_PARAM);

    (void)memspace_size;

    handle = ngs_alloc(NGS_KIND_SYSTEM);
    if (!handle)
        NGS_LEAVE(SCE_NGS_ERROR_OUT_OF_ASSETS);

    ngs_render_reset();
    ngs_render_configure(params->granularity, params->sample_rate);

    NGS_TRACE("system init mem %p size %u racks %d voices %d granularity %d rate %d -> %u\n",
              memspace, memspace_size, params->max_racks, params->max_voices, params->granularity,
              params->sample_rate, handle);
    *system = handle;
    NGS_LEAVE(0);
}

EXPORT(SceNgs, 0xB9D971F2, int32_t, sceNgsSystemLock, SceNgsHSynSystem system)
{
    NGS_ENTER();

    if (!ngs_lookup(system, NGS_KIND_SYSTEM))
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_HANDLE);

    NGS_LEAVE(0);
}

EXPORT(SceNgs, 0x4A25BEBC, int32_t, sceNgsSystemRelease, SceNgsHSynSystem system)
{
    NGS_ENTER();

    if (!ngs_lookup(system, NGS_KIND_SYSTEM))
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_HANDLE);

    ngs_release_system_locked(system);
    NGS_LEAVE(0);
}

EXPORT(SceNgs, 0x64D80013, int32_t, sceNgsSystemSetFlags, SceNgsHSynSystem system,
       uint32_t system_flags)
{
    NGS_ENTER();

    if (!ngs_lookup(system, NGS_KIND_SYSTEM))
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_HANDLE);

    (void)system_flags;
    NGS_LEAVE(0);
}

EXPORT(SceNgs, 0x5ADD22DC, int32_t, sceNgsSystemSetParamErrorCallback, SceNgsHSynSystem system,
       SceNgsParamsErrorCallbackFunc callback)
{
    NgsObject *object;

    NGS_ENTER();

    object = ngs_lookup(system, NGS_KIND_SYSTEM);
    if (!object)
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_HANDLE);

    object->callback = (void *)callback;
    NGS_LEAVE(0);
}

EXPORT(SceNgs, 0x0A93EA96, int32_t, sceNgsSystemUnlock, SceNgsHSynSystem system)
{
    NGS_ENTER();

    if (!ngs_lookup(system, NGS_KIND_SYSTEM))
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_HANDLE);

    NGS_LEAVE(0);
}

EXPORT(SceNgs, 0x684F080C, int32_t, sceNgsSystemUpdate, SceNgsHSynSystem system)
{
    NGS_ENTER();

    if (!ngs_lookup(system, NGS_KIND_SYSTEM))
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_HANDLE);

    /* Callbacks are queued by the real mixer; render one granularity here. */
    {
        static unsigned int updates;

        if (ngs_trace_enabled() && (updates < 8 || (updates % 1000) == 0))
            fprintf(stderr, "SceNgs: system update %u (#%u)\n", system, updates);
        updates++;
    }

    ngs_render_update();
    pthread_mutex_unlock(&g_lock);
    ngs_render_dispatch_callbacks();
    return 0;
}

/* ------------------------------------------------------------------------- */
/* Voices                                                                    */
/* ------------------------------------------------------------------------- */

EXPORT(SceNgs, 0x9AB87E71, int32_t, sceNgsVoiceBypassModule, SceNgsHVoice voice_handle,
       uint32_t module, uint32_t bypass_flag)
{
    NgsObject *voice;

    NGS_ENTER();

    voice = ngs_lookup(voice_handle, NGS_KIND_VOICE);
    if (!voice)
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_HANDLE);

    (void)module;
    voice->bypassed = bypass_flag ? 1 : 0;
    NGS_LEAVE(0);
}

#define VOICE_DEF(nid, name, slot)                                                                 \
    EXPORT(SceNgs, nid, const SceNgsVoiceDefinition *, name, void)                                 \
    {                                                                                              \
        NGS_TRACE("voice definition " #name " -> %p\n",                                          \
                  (void *)(uintptr_t)(VOICE_DEF_BASE + (slot)));                                   \
        return (const SceNgsVoiceDefinition *)(uintptr_t)(VOICE_DEF_BASE + (slot));                \
    }

VOICE_DEF(0x14EF65A0, sceNgsVoiceDefGetAtrac9Voice, NGS_BUSS_ATRAC9)
VOICE_DEF(0x0E0ACB68, sceNgsVoiceDefGetCompressorBuss, NGS_BUSS_COMPRESSOR)
VOICE_DEF(0x1AF83512, sceNgsVoiceDefGetCompressorSideChainBuss, NGS_BUSS_SIDE_CHAIN)
VOICE_DEF(0x4D705E3E, sceNgsVoiceDefGetDelayBuss, NGS_BUSS_DELAY)
VOICE_DEF(0xAAD90DEB, sceNgsVoiceDefGetDistortionBuss, NGS_BUSS_DISTORTION)
VOICE_DEF(0xF6B68C31, sceNgsVoiceDefGetEnvelopeBuss, NGS_BUSS_ENVELOPE)
VOICE_DEF(0xF964120E, sceNgsVoiceDefGetEqBuss, NGS_BUSS_EQUALIZATION)
VOICE_DEF(0x79A121D1, sceNgsVoiceDefGetMasterBuss, NGS_BUSS_MASTER)
VOICE_DEF(0xE0AC8776, sceNgsVoiceDefGetMixerBuss, NGS_BUSS_MIXER)
VOICE_DEF(0x214485D6, sceNgsVoiceDefGetPauserBuss, NGS_BUSS_PAUSER)
VOICE_DEF(0xFBE515D4, sceNgsVoiceDefGetPitchShiftBuss, NGS_BUSS_PITCH_SHIFT)
VOICE_DEF(0x9DCF50F5, sceNgsVoiceDefGetReverbBuss, NGS_BUSS_REVERB)
VOICE_DEF(0x1F51C2BA, sceNgsVoiceDefGetSasEmuVoice, NGS_BUSS_SAS_EMULATION)
VOICE_DEF(0xCD63A2BF, sceNgsVoiceDefGetScreamAtrac9Voice, NGS_BUSS_SCREAM_ATRAC9)
VOICE_DEF(0xCE53BC33, sceNgsVoiceDefGetScreamVoice, NGS_BUSS_SCREAM)
VOICE_DEF(0x45CF2A73, sceNgsVoiceDefGetSimpleAtrac9Voice, NGS_BUSS_SIMPLE_ATRAC9)
VOICE_DEF(0x0D5399CF, sceNgsVoiceDefGetSimpleVoice, NGS_BUSS_SIMPLE)
VOICE_DEF(0xE9B572B7, sceNgsVoiceDefGetTemplate1, NGS_BUSS_SIMPLE)

EXPORT(SceNgs, 0x5551410D, int32_t, sceNgsVoiceGetInfo, SceNgsHVoice voice_handle,
       SceNgsVoiceInfo *info)
{
    NgsObject *voice;

    NGS_ENTER();

    voice = ngs_lookup(voice_handle, NGS_KIND_VOICE);
    if (!voice)
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_HANDLE);
    if (!info)
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_PARAM);

    memset(info, 0, sizeof(*info));
    if (!voice->initialized)
        info->voice_state = SCE_NGS_VOICE_STATE_AVAILABLE;
    else if (ngs_render_voice_finished(voice_handle)) {
        if (ngs_trace_enabled() && voice->playing) {
            static unsigned int logged;

            if (logged++ < 20)
                fprintf(stderr, "SceNgs: voice %u finished, reporting available\n",
                        voice_handle);
        }
        info->voice_state = SCE_NGS_VOICE_STATE_AVAILABLE;
    } else if (voice->keyed_off)
        info->voice_state = SCE_NGS_VOICE_STATE_KEY_OFF;
    else if (voice->paused)
        info->voice_state = SCE_NGS_VOICE_STATE_PAUSED;
    else if (voice->playing)
        info->voice_state = SCE_NGS_VOICE_STATE_ACTIVE;

    info->num_modules = 1;
    info->num_inputs = 1;
    info->num_outputs = 1;
    info->num_patches_per_output =
        voice->patches_per_output > 0 ? (uint32_t)voice->patches_per_output : 1;
    info->update_passed = ngs_render_voice_update_passed(voice_handle);

    {
        int buss = (int)((uintptr_t)voice->definition - VOICE_DEF_BASE);

        if (buss >= 0 && buss <= NGS_BUSS_NORMAL_PLAYER) {
            info->num_modules = (uint32_t)ngs_render_module_count(buss);
            info->num_outputs = (uint32_t)ngs_render_output_count(buss);
        }
    }

    NGS_LEAVE(0);
}

EXPORT(SceNgs, 0x431BF3AB, int32_t, sceNgsVoiceGetModuleBypass, SceNgsHVoice voice_handle,
       uint32_t module, uint32_t *bypass_flag)
{
    NgsObject *voice;

    NGS_ENTER();

    voice = ngs_lookup(voice_handle, NGS_KIND_VOICE);
    if (!voice)
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_HANDLE);
    if (!bypass_flag)
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_PARAM);

    (void)module;
    *bypass_flag = voice->bypassed ? SCE_NGS_MODULE_FLAG_BYPASSED : SCE_NGS_MODULE_FLAG_NOT_BYPASSED;
    NGS_LEAVE(0);
}

EXPORT(SceNgs, 0xB307185E, int32_t, sceNgsVoiceGetModuleType, SceNgsHVoice voice_handle,
       uint32_t module, SceNgsModuleID *module_type)
{
    NGS_ENTER();

    if (!ngs_lookup(voice_handle, NGS_KIND_VOICE))
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_HANDLE);
    if (!module_type)
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_PARAM);

    (void)module;
    *module_type = 0;
    NGS_LEAVE(0);
}

EXPORT(SceNgs, 0x01A52E3A, int32_t, sceNgsVoiceGetOutputPatch, SceNgsHVoice voice_handle,
       int32_t output_index, int32_t sub_index, SceNgsHPatch *patch_handle)
{
    NGS_ENTER();

    if (!ngs_lookup(voice_handle, NGS_KIND_VOICE))
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_HANDLE);
    if (!patch_handle)
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_PARAM);

    *patch_handle = 0;
    for (uint32_t i = 0; i < NGS_MAX_OBJECTS; i++) {
        NgsObject *object = &g_objects[i];

        if (object->used && object->kind == NGS_KIND_PATCH && object->source == voice_handle &&
            object->output_index == output_index && object->sub_index == sub_index) {
            *patch_handle = ngs_handle(i, NGS_KIND_PATCH);
            break;
        }
    }

    NGS_LEAVE(0);
}

EXPORT(SceNgs, 0x4CBE08F3, int32_t, sceNgsVoiceGetParamsOutOfRange, SceNgsHVoice voice_handle,
       uint32_t module, char *message_buffer)
{
    NGS_ENTER();

    if (!ngs_lookup(voice_handle, NGS_KIND_VOICE))
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_HANDLE);
    if (!message_buffer)
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_PARAM);

    (void)module;
    memcpy(message_buffer, "No value was out of range\n", 27);
    NGS_LEAVE(0);
}

EXPORT(SceNgs, 0xC9B8C0B4, int32_t, sceNgsVoiceGetStateData, SceNgsHVoice voice_handle,
       uint32_t module, void *memory, uint32_t mem_size)
{
    NGS_ENTER();

    if (!ngs_lookup(voice_handle, NGS_KIND_VOICE))
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_HANDLE);
    if (!memory && mem_size)
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_PARAM);

    (void)module;
    ngs_render_get_state(voice_handle, module, memory, mem_size);

    if (ngs_trace_enabled()) {
        static unsigned int calls;

        if (calls < 8) {
            const int16_t *samples = memory;

            fprintf(stderr, "SceNgs: get state data voice %u module %u size %u samples %d %d %d %d\n",
                    voice_handle, module, mem_size, samples ? samples[0] : 0,
                    samples ? samples[1] : 0, samples ? samples[2] : 0, samples ? samples[3] : 0);
        }
        calls++;
    }

    NGS_LEAVE(0);
}

EXPORT(SceNgs, 0x1DDBEBEB, int32_t, sceNgsVoiceInit, SceNgsHVoice voice_handle,
       const SceNgsVoicePreset *preset, uint32_t init_flags)
{
    NgsObject *voice;

    NGS_ENTER();

    voice = ngs_lookup(voice_handle, NGS_KIND_VOICE);
    if (!voice)
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_HANDLE);

    voice->initialized = 1;
    voice->playing = 0;
    voice->paused = 0;
    voice->keyed_off = 0;

    NGS_TRACE("voice init %u preset %p flags 0x%x\n", voice_handle, (const void *)preset,
              init_flags);

    if (init_flags & SCE_NGS_VOICE_INIT_CALLBACKS) {
        voice->callback = NULL;
        voice->callback_user_data = NULL;
    }

    if (init_flags & SCE_NGS_VOICE_INIT_ROUTING) {
        for (uint32_t i = 0; i < NGS_MAX_OBJECTS; i++) {
            NgsObject *object = &g_objects[i];

            if (object->used && object->kind == NGS_KIND_PATCH &&
                (object->source == voice_handle || object->dest == voice_handle))
                ngs_free(ngs_handle(i, NGS_KIND_PATCH), NGS_KIND_PATCH);
        }
    }

    (void)preset;
    NGS_LEAVE(0);
}

EXPORT(SceNgs, 0xBB13373D, int32_t, sceNgsVoiceKeyOff, SceNgsHVoice voice_handle)
{
    NgsObject *voice;

    NGS_ENTER();

    voice = ngs_lookup(voice_handle, NGS_KIND_VOICE);
    if (!voice)
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_HANDLE);

    voice->initialized = 1;
    voice->keyed_off = 1;
    voice->paused = 0;
    ngs_render_voice_key_off(voice_handle);
    NGS_TRACE("voice key off %u\n", voice_handle);
    NGS_LEAVE(0);
}

EXPORT(SceNgs, 0x0E291AAD, int32_t, sceNgsVoiceKill, SceNgsHVoice voice_handle)
{
    NgsObject *voice;

    NGS_ENTER();

    voice = ngs_lookup(voice_handle, NGS_KIND_VOICE);
    if (!voice)
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_HANDLE);

    voice->playing = 0;
    voice->paused = 0;
    voice->keyed_off = 0;
    ngs_render_voice_kill(voice_handle);
    NGS_LEAVE(0);
}

EXPORT(SceNgs, 0xAB6BEF8F, int32_t, sceNgsVoiceLockParams, SceNgsHVoice voice_handle,
       uint32_t module, SceNgsParamsID params_interface_id, SceNgsBufferInfo *params_buffer)
{
    NgsObject *voice;
    void *buffer;

    NGS_ENTER();

    voice = ngs_lookup(voice_handle, NGS_KIND_VOICE);
    if (!voice)
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_HANDLE);
    if (!params_buffer)
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_PARAM);
    if (voice->lock_active)
        NGS_LEAVE(SCE_NGS_ERROR_RESOURCE_LOCKED);

    (void)params_interface_id;

    if (!voice->locked_params) {
        voice->locked_params = calloc(1, NGS_LOCK_SIZE);
        if (!voice->locked_params)
            NGS_LEAVE(SCE_NGS_ERROR_INTERNAL_ALLOC);
    }

    buffer = voice->locked_params;
    if (voice->params_shadow)
        memcpy(buffer, voice->params_shadow, NGS_LOCK_SIZE);
    else
        memset(buffer, 0, NGS_LOCK_SIZE);

    voice->locked_module = module;
    voice->lock_active = 1;
    params_buffer->data = buffer;
    params_buffer->size = NGS_LOCK_SIZE;
    NGS_TRACE("voice lock params %u module %u id 0x%x -> %p/%u\n", voice_handle, module,
              (unsigned)params_interface_id, buffer, NGS_LOCK_SIZE);
    NGS_LEAVE(0);
}

static int32_t ngs_voice_patch_set_volume_impl(SceNgsHPatch patch_handle, int32_t output_channel,
                                               int32_t input_channel, float volume)
{
    NgsObject *patch;

    NGS_ENTER();

    patch = ngs_lookup(patch_handle, NGS_KIND_PATCH);
    if (!patch)
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_HANDLE);
    if (output_channel < 0 || output_channel >= SCE_NGS_MAX_SYSTEM_CHANNELS || input_channel < 0 ||
        input_channel >= SCE_NGS_MAX_SYSTEM_CHANNELS)
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_PARAM);

    patch->matrix[output_channel][input_channel] = volume;
    ngs_render_patch_volume(patch_handle, (const float(*)[2])patch->matrix);
    NGS_TRACE("patch volume %u [%d][%d] = %f\n", patch_handle, output_channel, input_channel,
              (double)volume);
    NGS_LEAVE(0);
}

/* Host-side tests call this directly with the host's hard-float ABI. */
int32_t sceNgsVoicePatchSetVolume(SceNgsHPatch patch_handle, int32_t output_channel,
                                  int32_t input_channel, float volume)
{
    return ngs_voice_patch_set_volume_impl(patch_handle, output_channel, input_channel, volume);
}

static int32_t ngs_voice_patch_set_volume_softfp(SceNgsHPatch patch_handle, int32_t output_channel,
                                                 int32_t input_channel, float volume);
static int32_t ngs_voice_patch_set_volume_softfp(SceNgsHPatch patch_handle, int32_t output_channel,
                                                 int32_t input_channel, float volume)
{
    return ngs_voice_patch_set_volume_impl(patch_handle, output_channel, input_channel, volume);
}
EXPORT_FUNC(SceNgs, 0xA3C807BC, ngs_voice_patch_set_volume_softfp);

EXPORT(SceNgs, 0xBD6F57F0, int32_t, sceNgsVoicePatchSetVolumes, SceNgsHPatch patch_handle,
       int32_t output_channel, const float *volumes, int32_t volume_count)
{
    NgsObject *patch;

    NGS_ENTER();

    patch = ngs_lookup(patch_handle, NGS_KIND_PATCH);
    if (!patch)
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_HANDLE);
    if (!volumes || volume_count <= 0 || output_channel < 0 ||
        output_channel >= SCE_NGS_MAX_SYSTEM_CHANNELS)
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_PARAM);

    for (int32_t i = 0; i < volume_count && i < SCE_NGS_MAX_SYSTEM_CHANNELS; i++)
        patch->matrix[output_channel][i] = volumes[i];

    ngs_render_patch_volume(patch_handle, (const float(*)[2])patch->matrix);
    NGS_TRACE("patch volumes %u [%d] = %f %f\n", patch_handle, output_channel,
              (double)volumes[0], volume_count > 1 ? (double)volumes[1] : 0.0);
    NGS_LEAVE(0);
}

EXPORT(SceNgs, 0xA0F5402D, int32_t, sceNgsVoicePatchSetVolumesMatrix, SceNgsHPatch patch_handle,
       const SceNgsVolumeMatrix *matrix)
{
    NgsObject *patch;

    NGS_ENTER();

    patch = ngs_lookup(patch_handle, NGS_KIND_PATCH);
    if (!patch)
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_HANDLE);
    if (!matrix)
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_PARAM);

    memcpy(patch->matrix, matrix->matrix, sizeof(patch->matrix));
    ngs_render_patch_volume(patch_handle, matrix->matrix);
    NGS_TRACE("patch matrix %u: %f %f / %f %f\n", patch_handle, (double)matrix->matrix[0][0],
              (double)matrix->matrix[0][1], (double)matrix->matrix[1][0],
              (double)matrix->matrix[1][1]);
    NGS_LEAVE(0);
}

EXPORT(SceNgs, 0xD7786E99, int32_t, sceNgsVoicePause, SceNgsHVoice voice_handle)
{
    NgsObject *voice;

    NGS_ENTER();

    voice = ngs_lookup(voice_handle, NGS_KIND_VOICE);
    if (!voice)
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_HANDLE);

    voice->paused = 1;
    ngs_render_voice_pause(voice_handle);
    NGS_LEAVE(0);
}

EXPORT(SceNgs, 0xFA0A0F34, int32_t, sceNgsVoicePlay, SceNgsHVoice voice_handle)
{
    NgsObject *voice;

    NGS_ENTER();

    voice = ngs_lookup(voice_handle, NGS_KIND_VOICE);
    if (!voice)
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_HANDLE);

    voice->initialized = 1;
    voice->playing = 1;
    voice->paused = 0;
    voice->keyed_off = 0;
    ngs_render_voice_play(voice_handle);
    NGS_TRACE("voice play %u\n", voice_handle);
    NGS_LEAVE(0);
}

EXPORT(SceNgs, 0x54CFB981, int32_t, sceNgsVoiceResume, SceNgsHVoice voice_handle)
{
    NgsObject *voice;

    NGS_ENTER();

    voice = ngs_lookup(voice_handle, NGS_KIND_VOICE);
    if (!voice)
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_HANDLE);

    voice->paused = 0;
    ngs_render_voice_resume(voice_handle);
    NGS_LEAVE(0);
}

EXPORT(SceNgs, 0x17A6F564, int32_t, sceNgsVoiceSetFinishedCallback, SceNgsHVoice voice_handle,
       SceNgsCallbackFunc callback, void *user_data)
{
    NgsObject *voice;

    NGS_ENTER();

    voice = ngs_lookup(voice_handle, NGS_KIND_VOICE);
    if (!voice)
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_HANDLE);

    voice->finished_callback = (void *)callback;
    voice->finished_user = user_data;
    ngs_render_voice_callbacks(voice_handle, voice->module_callback, voice->module_callback_user,
                               voice->finished_callback, voice->finished_user);
    NGS_TRACE("voice set finished callback %u cb %p user %p\n", voice_handle, (void *)callback,
              user_data);
    NGS_LEAVE(0);
}

EXPORT(SceNgs, 0x24E909A8, int32_t, sceNgsVoiceSetModuleCallback, SceNgsHVoice voice_handle,
       uint32_t module, SceNgsModuleCallbackFunc callback, void *user_data)
{
    NgsObject *voice;

    NGS_ENTER();

    voice = ngs_lookup(voice_handle, NGS_KIND_VOICE);
    if (!voice)
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_HANDLE);

    voice->module_callback = (void *)callback;
    voice->module_callback_user = user_data;
    ngs_render_voice_callbacks(voice_handle, voice->module_callback, voice->module_callback_user,
                               voice->finished_callback, voice->finished_user);
    NGS_TRACE("voice set module callback %u module %u cb %p user %p\n", voice_handle, module,
              (void *)callback, user_data);
    NGS_LEAVE(0);
}

EXPORT(SceNgs, 0xFB8174B1, int32_t, sceNgsVoiceSetParamsBlock, SceNgsHVoice voice_handle,
       const SceNgsModuleParamHeader *param_data, uint32_t size, int32_t *error_count)
{
    NgsObject *voice;

    NGS_ENTER();

    voice = ngs_lookup(voice_handle, NGS_KIND_VOICE);
    if (!voice)
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_HANDLE);
    if (!param_data && size)
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_PARAM);

    if (error_count)
        *error_count = 0;

    if (param_data && size) {
        const uint8_t *cursor = (const uint8_t *)param_data;
        const uint8_t *end = cursor + size;

        while (cursor + sizeof(SceNgsModuleParamHeader) + sizeof(SceNgsParamsDescriptor) <= end) {
            const SceNgsModuleParamHeader *header = (const SceNgsModuleParamHeader *)cursor;
            const SceNgsParamsDescriptor *descriptor =
                (const SceNgsParamsDescriptor *)(header + 1);

            if (descriptor->size > (uint32_t)(end - cursor) || descriptor->size < sizeof(*descriptor))
                break;
            if (header->module_index == 0) {
                ngs_render_voice_params(voice_handle, 0, descriptor, descriptor->size);

                /* sceNgsVoiceLockParams hands the caller the live module
                   parameters so it can edit a few fields and unlock. Seed that
                   buffer from the block, or those edits lose the rest of the
                   configuration (and the descriptor's size becomes zero). */
                if (!voice->params_shadow)
                    voice->params_shadow = calloc(1, NGS_LOCK_SIZE);
                if (voice->params_shadow) {
                    memset(voice->params_shadow, 0, NGS_LOCK_SIZE);
                    memcpy(voice->params_shadow, descriptor, descriptor->size);
                }
            }
            cursor += sizeof(*header) + descriptor->size;
        }
    }

    if (ngs_trace_enabled()) {
        const SceNgsParamsDescriptor *descr =
            param_data ? (const SceNgsParamsDescriptor *)(param_data + 1) : NULL;
        const uint32_t *words = (const uint32_t *)descr;

        fprintf(stderr,
                "SceNgs: set params block voice %u size %u module %d channel %d descr 0x%x/%u\n",
                voice_handle, size, param_data ? param_data->module_index : -1,
                param_data ? param_data->channel_index : -1, descr ? (unsigned)descr->id : 0,
                descr ? descr->size : 0);
        if (descr && descr->size >= 32)
            fprintf(stderr, "SceNgs:   params: %08x %08x %08x %08x %08x %08x %08x %08x\n",
                    words[2], words[3], words[4], words[5], words[6], words[7], words[8], words[9]);
    }

    NGS_LEAVE(0);
}

EXPORT(SceNgs, 0x8A88E665, int32_t, sceNgsVoiceSetPreset, SceNgsHVoice voice_handle,
       const SceNgsVoicePreset *voice_preset)
{
    NGS_ENTER();

    if (!ngs_lookup(voice_handle, NGS_KIND_VOICE))
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_HANDLE);

    (void)voice_preset;
    NGS_TRACE("voice set preset %u preset %p data %d/%u bypass %d/%u\n", voice_handle,
              (const void *)voice_preset, voice_preset ? voice_preset->preset_data_offset : -1,
              voice_preset ? voice_preset->preset_data_size : 0,
              voice_preset ? voice_preset->bypass_flags_offset : -1,
              voice_preset ? voice_preset->bypass_flags_count : 0);
    NGS_LEAVE(0);
}

EXPORT(SceNgs, 0x3D46D8A7, int32_t, sceNgsVoiceUnlockParams, SceNgsHVoice voice_handle,
       uint32_t module)
{
    NgsObject *voice;

    NGS_ENTER();

    voice = ngs_lookup(voice_handle, NGS_KIND_VOICE);
    if (!voice)
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_HANDLE);

    if (!voice->lock_active)
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_STATE);
    if (voice->locked_module != module)
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_PARAM);

    if (ngs_trace_enabled()) {
        const uint32_t *words = voice->locked_params;

        NGS_TRACE("voice unlock params %u module %u\n", voice_handle, module);
        if (words) {
            for (int row = 0; row < 3; row++)
                fprintf(stderr,
                        "SceNgs:   %08x %08x %08x %08x %08x %08x %08x %08x\n",
                        words[row * 8 + 0], words[row * 8 + 1], words[row * 8 + 2],
                        words[row * 8 + 3], words[row * 8 + 4], words[row * 8 + 5],
                        words[row * 8 + 6], words[row * 8 + 7]);
        }
    }

    if (!voice->params_shadow)
        voice->params_shadow = calloc(1, NGS_LOCK_SIZE);
    if (voice->params_shadow)
        memcpy(voice->params_shadow, voice->locked_params, NGS_LOCK_SIZE);

    if (module == 0 && voice->locked_params) {
        const SceNgsParamsDescriptor *descriptor = voice->locked_params;

        if (descriptor->size >= sizeof(*descriptor) && descriptor->size <= NGS_LOCK_SIZE)
            ngs_render_voice_params(voice_handle, module, voice->locked_params, descriptor->size);
    }
    voice->lock_active = 0;
    NGS_LEAVE(0);
}

/* ------------------------------------------------------------------------- */
/* Sulpha tracing                                                            */
/* ------------------------------------------------------------------------- */

EXPORT(SceNgs, 0x5FD8AEDB, int32_t, sceSulphaNgsGetDefaultConfig, SceSulphaNgsConfig *config)
{
    if (!config)
        return SCE_NGS_ERROR_INVALID_PARAM;

    config->max_named_samples = 1024;
    config->api_trace_buffer_size = 4096;
    return 0;
}

EXPORT(SceNgs, 0x793E3E8C, int32_t, sceSulphaNgsGetNeededMemory,
       const SceSulphaNgsConfig *config, uint32_t *size_in_bytes)
{
    uint64_t total;

    if (!config || !size_in_bytes)
        return SCE_NGS_ERROR_INVALID_PARAM;

    total = (uint64_t)config->max_named_samples * 32 + config->api_trace_buffer_size + 0x1000;
    if (total > 0x01000000ull)
        total = 0x01000000ull;

    *size_in_bytes = ((uint32_t)total + 0xf) & ~0xfu;
    return 0;
}

EXPORT(SceNgs, 0xAFCD824F, int32_t, sceSulphaNgsInit, const SceSulphaNgsConfig *config,
       void *buffer, uint32_t size_in_bytes)
{
    (void)config;
    (void)buffer;
    (void)size_in_bytes;
    return 0;
}

EXPORT(SceNgs, 0x251AF6A9, int32_t, sceSulphaNgsSetRackName, SceNgsHRack rack_handle,
       const char *name)
{
    NGS_ENTER();

    if (!ngs_lookup(rack_handle, NGS_KIND_RACK))
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_HANDLE);

    (void)name;
    NGS_LEAVE(0);
}

EXPORT(SceNgs, 0x54EC5B8D, int32_t, sceSulphaNgsSetSampleName, const void *location,
       uint32_t length, const char *name)
{
    if (!location || !length)
        return SCE_NGS_ERROR_INVALID_PARAM;

    (void)name;
    return 0;
}

EXPORT(SceNgs, 0x2F3F7515, int32_t, sceSulphaNgsSetSynthName, SceNgsHSynSystem synth_handle,
       const char *name)
{
    NGS_ENTER();

    if (!ngs_lookup(synth_handle, NGS_KIND_SYSTEM))
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_HANDLE);

    (void)name;
    NGS_LEAVE(0);
}

EXPORT(SceNgs, 0x508975BD, int32_t, sceSulphaNgsSetVoiceName, SceNgsHVoice voice_handle,
       const char *name)
{
    NGS_ENTER();

    if (!ngs_lookup(voice_handle, NGS_KIND_VOICE))
        NGS_LEAVE(SCE_NGS_ERROR_INVALID_HANDLE);

    (void)name;
    NGS_LEAVE(0);
}

EXPORT(SceNgs, 0xD124BFB1, int32_t, sceSulphaNgsShutdown, void)
{
    return 0;
}

EXPORT(SceNgs, 0xDC7C0F05, int32_t, sceSulphaNgsTrace, const char *message)
{
    (void)message;
    return 0;
}

DECLARE_LIBRARY(SceNgs, 0xB01598D9);
