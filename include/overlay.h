#ifndef VITA2NATIVE_OVERLAY_H
#define VITA2NATIVE_OVERLAY_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Bottom-of-screen overlay variants.
 *
 * default: the embedded presentation artwork.
 * none:    nothing outside the guest frame (black bars).
 * stats:   the debug performance banner (VITA2NATIVE_DEBUG_STATS_OVERLAY is a
 *          legacy alias for this mode).
 * modern:  a generated banner built from the title's sce_sys assets found
 *          beside the eboot.bin: param.sfo, icon0.png and the livearea artwork.
 *          Falls back to default when any of them cannot be loaded.
 */
typedef enum {
    V2N_OVERLAY_DEFAULT = 0,
    V2N_OVERLAY_NONE,
    V2N_OVERLAY_STATS,
    V2N_OVERLAY_MODERN,
} V2NOverlayMode;

/* The selected variant. VITA2NATIVE_VIDEO_OVERLAY=default|none|stats|modern. */
V2NOverlayMode v2n_overlay_mode(void);

/*
 * Resolves the modern banner from the title path once at startup. A modern
 * request that cannot load the title's metadata or artwork switches back to
 * default before any video is created.
 */
void v2n_overlay_init(const char *exe_path);

/*
 * The generated modern banner as opaque, top-down RGBA pixels (640x117),
 * or NULL when the modern variant is not available.
 */
const uint32_t *v2n_overlay_modern_image(int *width, int *height);

#ifdef __cplusplus
}
#endif

#endif
