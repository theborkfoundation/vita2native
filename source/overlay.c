/*
 * Bottom-of-screen overlay variants and the generated "modern" banner.
 *
 * The modern banner is built once at startup from the assets beside the
 * title's eboot.bin:
 *   sce_sys/param.sfo                   title
 *   sce_sys/icon0.png                   square game icon
 *   sce_sys/livearea/contents/bg*.png   artwork (pic0.png as fallback)
 *
 * Its Ukiyo-e treatment is composed in software into the same 640x117 RGBA
 * layout as the stats banner, so the presenter uploads both the same way.
 */
#include "overlay.h"
#include "settings.h"

#include <ctype.h>
#include <dirent.h>
#include <limits.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdouble-promotion"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#define STB_IMAGE_STATIC
#define STBI_ONLY_PNG
#define STBI_NO_GIF
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#include "v2n_serif_font.h"

#define OVERLAY_W 640
#define OVERLAY_H 117

typedef struct {
    uint8_t r, g, b;
} Rgb;

static V2NOverlayMode g_mode;
static bool g_mode_loaded;
static bool g_modern_valid;
static union {
    uint32_t words[OVERLAY_W * OVERLAY_H];
    uint8_t bytes[OVERLAY_W * OVERLAY_H * 4];
} g_modern_banner;

static V2NOverlayMode parse_mode(void)
{
    const char *value = vita2native_env_str("VITA2NATIVE_VIDEO_OVERLAY");

    if (!value || !value[0]) {
        if (vita2native_env_flag("VITA2NATIVE_DEBUG_STATS_OVERLAY"))
            return V2N_OVERLAY_STATS;
        return V2N_OVERLAY_DEFAULT;
    }
    if (strcasecmp(value, "default") == 0)
        return V2N_OVERLAY_DEFAULT;
    if (strcasecmp(value, "none") == 0)
        return V2N_OVERLAY_NONE;
    if (strcasecmp(value, "stats") == 0)
        return V2N_OVERLAY_STATS;
    if (strcasecmp(value, "modern") == 0)
        return V2N_OVERLAY_MODERN;

    fprintf(stderr,
            "vita2native: VITA2NATIVE_VIDEO_OVERLAY=\"%s\" is not default, none, stats or "
            "modern; using default\n",
            value);
    return V2N_OVERLAY_DEFAULT;
}

V2NOverlayMode v2n_overlay_mode(void)
{
    if (!g_mode_loaded) {
        g_mode = parse_mode();
        g_mode_loaded = true;
    }
    return g_mode;
}

/* ------------------------------------------------------------------------- */
/* Image helpers
 * ------------------------------------------------------------------------- */

static bool is_regular_file(const char *path)
{
    struct stat st;

    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

static bool join_path(char *out, size_t out_size, const char *dir, const char *name)
{
    size_t dir_len = strlen(dir);
    size_t name_len = strlen(name);

    if (dir_len + 1 + name_len + 1 > out_size)
        return false;
    memcpy(out, dir, dir_len);
    out[dir_len] = '/';
    memcpy(out + dir_len + 1, name, name_len + 1);
    return true;
}

static uint16_t read_u16le(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t read_u32le(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint8_t *read_file(const char *path, size_t limit, size_t *size_out)
{
    FILE *file;
    long length;
    uint8_t *data;

    if (!size_out || !is_regular_file(path))
        return NULL;
    file = fopen(path, "rb");
    if (!file)
        return NULL;
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return NULL;
    }
    length = ftell(file);
    if (length < 0 || (size_t)length > limit || fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return NULL;
    }
    data = malloc((size_t)length + 1);
    if (!data) {
        fclose(file);
        return NULL;
    }
    if (length > 0 && fread(data, 1, (size_t)length, file) != (size_t)length) {
        free(data);
        fclose(file);
        return NULL;
    }
    fclose(file);
    data[length] = '\0';
    *size_out = (size_t)length;
    return data;
}

static uint8_t *load_image(const char *path, int *width, int *height, int components)
{
    uint8_t *pixels;
    int channels = 0;

    if (!is_regular_file(path))
        return NULL;
    pixels = stbi_load(path, width, height, &channels, components);
    if (!pixels)
        return NULL;
    if (*width <= 0 || *height <= 0 || *width > 8192 || *height > 8192) {
        stbi_image_free(pixels);
        return NULL;
    }
    return pixels;
}

static void blend_pixel(uint8_t *canvas, int x, int y, int r, int g, int b, int alpha)
{
    uint8_t *pixel;
    int inv;

    if (x < 0 || y < 0 || x >= OVERLAY_W || y >= OVERLAY_H || alpha <= 0)
        return;
    pixel = canvas + ((size_t)y * OVERLAY_W + (size_t)x) * 4;
    if (alpha >= 255) {
        pixel[0] = (uint8_t)r;
        pixel[1] = (uint8_t)g;
        pixel[2] = (uint8_t)b;
        pixel[3] = 255;
        return;
    }
    inv = 255 - alpha;
    pixel[0] = (uint8_t)((pixel[0] * inv + r * alpha + 127) / 255);
    pixel[1] = (uint8_t)((pixel[1] * inv + g * alpha + 127) / 255);
    pixel[2] = (uint8_t)((pixel[2] * inv + b * alpha + 127) / 255);
    pixel[3] = 255;
}

/* Average a source RGB rectangle [sx0,sx1) x [sy0,sy1) into one pixel. */
static Rgb sample_rgb_area(const uint8_t *src, int sw, int sh, float sx0, float sy0, float sx1,
                           float sy1)
{
    int x0 = (int)floorf(sx0), x1 = (int)ceilf(sx1) - 1;
    int y0 = (int)floorf(sy0), y1 = (int)ceilf(sy1) - 1;
    float r = 0.0f, g = 0.0f, b = 0.0f, total = 0.0f;
    Rgb out;

    if (x0 < 0)
        x0 = 0;
    if (y0 < 0)
        y0 = 0;
    if (x1 >= sw)
        x1 = sw - 1;
    if (y1 >= sh)
        y1 = sh - 1;
    for (int yy = y0; yy <= y1; yy++) {
        float top = (float)yy, bottom = (float)(yy + 1);
        float wy = (sy1 < bottom ? sy1 : bottom) - (sy0 > top ? sy0 : top);
        if (wy <= 0.0f)
            continue;
        for (int xx = x0; xx <= x1; xx++) {
            float left = (float)xx, right = (float)(xx + 1);
            float wx = (sx1 < right ? sx1 : right) - (sx0 > left ? sx0 : left);
            float weight;
            const uint8_t *p;

            if (wx <= 0.0f)
                continue;
            weight = wx * wy;
            p = src + ((size_t)yy * (size_t)sw + (size_t)xx) * 3;
            r += (float)p[0] * weight;
            g += (float)p[1] * weight;
            b += (float)p[2] * weight;
            total += weight;
        }
    }
    if (total <= 0.0f)
        return (Rgb){ 0, 0, 0 };
    out.r = (uint8_t)(r / total + 0.5f);
    out.g = (uint8_t)(g / total + 0.5f);
    out.b = (uint8_t)(b / total + 0.5f);
    return out;
}

/* ------------------------------------------------------------------------- */
/* Metadata and asset discovery
 * ------------------------------------------------------------------------- */

static void sanitize_title(const char *raw, char *out, size_t out_size)
{
    char tmp[256];
    size_t len = 0, out_len = 0;
    bool pending_space = false;

    if (!out_size)
        return;
    for (size_t i = 0; raw[i] && len + 1 < sizeof(tmp); i++) {
        unsigned char c = (unsigned char)raw[i];

        /* Drop the trademark sign; the title treatment stays plain text. */
        if (c == 0xE2 && (unsigned char)raw[i + 1] == 0x84 &&
            (unsigned char)raw[i + 2] == 0xA2) {
            i += 2;
            continue;
        }
        tmp[len++] = isspace(c) ? ' ' : (char)c;
    }
    tmp[len] = '\0';

    for (size_t i = 0; i < len; i++) {
        char c = tmp[i];

        if (c == ' ') {
            if (out_len > 0)
                pending_space = true;
            continue;
        }
        if (pending_space && out_len + 1 < out_size)
            out[out_len++] = ' ';
        pending_space = false;
        if (out_len + 1 < out_size)
            out[out_len++] = c;
    }
    out[out_len] = '\0';
}

static bool read_sfo_title(const char *path, char *title, size_t title_size)
{
    size_t size = 0;
    uint8_t *data = read_file(path, 64 * 1024, &size);
    uint32_t keys, values, count;
    char raw_title[256] = { 0 };
    char raw_short[256] = { 0 };
    bool ok = false;

    if (!data)
        return false;
    if (size < 20 || read_u32le(data) != 0x46535000u)
        goto done;
    keys = read_u32le(data + 8);
    values = read_u32le(data + 12);
    count = read_u32le(data + 16);
    if (count > (size - 20) / 16)
        count = (uint32_t)((size - 20) / 16);

    for (uint32_t i = 0; i < count; i++) {
        size_t entry = 20 + (size_t)i * 16;
        uint64_t key_at = (uint64_t)keys + read_u16le(data + entry);
        uint64_t val_at = (uint64_t)values + read_u32le(data + entry + 12);
        const char *key, *val;
        size_t key_max, val_max, val_len;

        if (key_at >= size || val_at >= size)
            continue;
        key = (const char *)(data + key_at);
        key_max = size - (size_t)key_at;
        if (!memchr(key, '\0', key_max))
            continue;
        val = (const char *)(data + val_at);
        val_max = size - (size_t)val_at;
        val_len = strnlen(val, val_max);
        if (strcmp(key, "TITLE") == 0 && !raw_title[0])
            snprintf(raw_title, sizeof(raw_title), "%.*s", (int)val_len, val);
        else if (strcmp(key, "STITLE") == 0 && !raw_short[0])
            snprintf(raw_short, sizeof(raw_short), "%.*s", (int)val_len, val);
    }

    if (raw_title[0])
        sanitize_title(raw_title, title, title_size);
    else if (raw_short[0])
        sanitize_title(raw_short, title, title_size);
    ok = title[0] != '\0';

done:
    free(data);
    return ok;
}

static bool template_bg_name(const char *template_path, char *name, size_t name_size)
{
    size_t size = 0;
    uint8_t *data = read_file(template_path, 64 * 1024, &size);
    const char *bg, *image, *open, *close, *start, *end;
    bool ok = false;

    if (!data)
        return false;
    bg = strstr((const char *)data, "<livearea-background");
    if (!bg)
        goto done;
    image = strstr(bg, "<image");
    if (!image)
        goto done;
    open = strchr(image, '>');
    if (!open)
        goto done;
    close = strstr(open + 1, "</image>");
    if (!close)
        goto done;
    start = open + 1;
    end = close;
    while (start < end && isspace((unsigned char)*start))
        start++;
    while (end > start && isspace((unsigned char)end[-1]))
        end--;
    if (end == start || (size_t)(end - start) >= name_size)
        goto done;
    for (const char *p = start; p < end; p++) {
        if (*p == '/' || *p == '\\' || *p == '\0')
            goto done;
    }
    memcpy(name, start, (size_t)(end - start));
    name[end - start] = '\0';
    ok = !(name[0] == '.' && (name[1] == '\0' || (name[1] == '.' && name[2] == '\0')));
done:
    free(data);
    return ok;
}

typedef struct {
    uint8_t *pixels;
    int width;
    int height;
} LoadedArt;

static uint8_t *try_load_art(const char *path, int *width, int *height)
{
    return load_image(path, width, height, 3);
}

static LoadedArt load_background(const char *game_dir)
{
    static const char *const common[] = { "bg.png", "bg0.png", "bg_temp.png" };
    LoadedArt art = { NULL, 0, 0 };
    char path[PATH_MAX];
    char name[128];
    char dir_path[PATH_MAX];
    DIR *dir;

    join_path(dir_path, sizeof(dir_path), game_dir, "sce_sys/livearea/contents");
    if (join_path(path, sizeof(path), dir_path, "template.xml") &&
        template_bg_name(path, name, sizeof(name)) &&
        join_path(path, sizeof(path), dir_path, name)) {
        art.pixels = try_load_art(path, &art.width, &art.height);
        if (art.pixels)
            return art;
    }

    for (size_t i = 0; i < sizeof(common) / sizeof(common[0]); i++) {
        if (!join_path(path, sizeof(path), dir_path, common[i]))
            continue;
        art.pixels = try_load_art(path, &art.width, &art.height);
        if (art.pixels)
            return art;
    }

    dir = opendir(dir_path);
    if (dir) {
        struct dirent *entry;

        while ((entry = readdir(dir)) != NULL) {
            size_t length = strlen(entry->d_name);

            if (entry->d_name[0] == '.' || length < 7)
                continue;
            if (strncasecmp(entry->d_name, "bg", 2) != 0 ||
                strcasecmp(entry->d_name + length - 4, ".png") != 0)
                continue;
            if (!join_path(path, sizeof(path), dir_path, entry->d_name))
                continue;
            art.pixels = try_load_art(path, &art.width, &art.height);
            if (art.pixels)
                break;
        }
        closedir(dir);
    }
    if (art.pixels)
        return art;

    if (join_path(path, sizeof(path), game_dir, "sce_sys/pic0.png")) {
        art.pixels = try_load_art(path, &art.width, &art.height);
    }
    return art;
}

/* ------------------------------------------------------------------------- */
/* Ukiyo-e banner
 * ------------------------------------------------------------------------- */

typedef struct {
    float at;
    float r, g, b;
} ToneStop;

static const ToneStop k_tones[] = {
    { 0.00f, 21.0f, 29.0f, 44.0f },    { 0.28f, 27.0f, 61.0f, 78.0f },
    { 0.52f, 79.0f, 118.0f, 120.0f }, { 0.72f, 206.0f, 177.0f, 126.0f },
    { 0.88f, 224.0f, 147.0f, 87.0f }, { 1.00f, 197.0f, 66.0f, 42.0f },
};

static Rgb ukiyoe_tone(float luma)
{
    Rgb out = { 0, 0, 0 };
    size_t count = sizeof(k_tones) / sizeof(k_tones[0]);

    if (luma <= k_tones[0].at)
        luma = k_tones[0].at;
    else if (luma >= k_tones[count - 1].at)
        luma = k_tones[count - 1].at;

    for (size_t i = 0; i + 1 < count; i++) {
        const ToneStop *a = &k_tones[i];
        const ToneStop *b = &k_tones[i + 1];
        float t;

        if (luma < a->at || luma > b->at)
            continue;
        t = (luma - a->at) / (b->at - a->at);
        out.r = (uint8_t)(a->r + (b->r - a->r) * t + 0.5f);
        out.g = (uint8_t)(a->g + (b->g - a->g) * t + 0.5f);
        out.b = (uint8_t)(a->b + (b->b - a->b) * t + 0.5f);
        return out;
    }
    return out;
}

static uint32_t hash2d(uint32_t x, uint32_t y)
{
    uint32_t h = x * 374761393u + y * 668265263u;

    h = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
}

static uint32_t rng_next(uint32_t *state)
{
    *state = *state * 1664525u + 1013904223u;
    return *state >> 16;
}

static void draw_arc(uint8_t *canvas, int cx, int cy, int radius, int r, int g, int b, int alpha)
{
    float arc_len = 3.14159265f * (float)radius;
    int steps = (int)(arc_len * 2.0f) + 16;
    int last_x = INT_MIN, last_y = INT_MIN;

    for (int i = 0; i <= steps; i++) {
        float t = 3.14159265f * (float)i / (float)steps;
        int px = (int)lroundf((float)cx + (float)radius * cosf(t));
        int py = (int)lroundf((float)cy - (float)radius * sinf(t));

        if (px == last_x && py == last_y)
            continue;
        last_x = px;
        last_y = py;
        blend_pixel(canvas, px, py, r, g, b, alpha);
    }
}

static void draw_ukiyoe_background(uint8_t *canvas, const uint8_t *art, int art_w, int art_h)
{
    float scale_x = (float)OVERLAY_W / (float)art_w;
    float scale_y = (float)OVERLAY_H / (float)art_h;
    float scale = scale_x > scale_y ? scale_x : scale_y;
    float visible_w = (float)OVERLAY_W / scale;
    float visible_h = (float)OVERLAY_H / scale;
    float origin_x = ((float)art_w - visible_w) * 0.5f;
    float origin_y = ((float)art_h - visible_h) * 0.68f;
    uint32_t rng = 62u;

    for (int y = 0; y < OVERLAY_H; y++) {
        for (int x = 0; x < OVERLAY_W; x++) {
            float sx0 = origin_x + (float)x / scale;
            float sx1 = origin_x + (float)(x + 1) / scale;
            float sy0 = origin_y + (float)y / scale;
            float sy1 = origin_y + (float)(y + 1) / scale;
            Rgb src = sample_rgb_area(art, art_w, art_h, sx0, sy0, sx1, sy1);
            float luma = (0.299f * (float)src.r + 0.587f * (float)src.g + 0.114f * (float)src.b) /
                         255.0f;
            Rgb tone = ukiyoe_tone(luma);
            int noise = (int)(hash2d((uint32_t)x, (uint32_t)y) % 11u) - 5;
            int pr = (int)tone.r + noise;
            int pg = (int)tone.g + noise;
            int pb = (int)tone.b + noise;
            uint8_t *pixel = canvas + ((size_t)y * OVERLAY_W + (size_t)x) * 4;

            if (pr < 0)
                pr = 0;
            else if (pr > 255)
                pr = 255;
            if (pg < 0)
                pg = 0;
            else if (pg > 255)
                pg = 255;
            if (pb < 0)
                pb = 0;
            else if (pb > 255)
                pb = 255;
            pixel[0] = (uint8_t)pr;
            pixel[1] = (uint8_t)pg;
            pixel[2] = (uint8_t)pb;
            pixel[3] = 255;
        }
    }

    /* Washi flecks. */
    for (int i = 0; i < 140; i++) {
        int x = (int)(rng_next(&rng) % OVERLAY_W);
        int y = (int)(rng_next(&rng) % OVERLAY_H);
        int alpha = 8 + (int)(rng_next(&rng) % 12);

        blend_pixel(canvas, x, y, 245, 232, 207, alpha);
        if (rng_next(&rng) % 10u < 3u) {
            int length = 2 + (int)(rng_next(&rng) % 6);
            int dy = (int)(rng_next(&rng) % 3u) - 1;

            for (int k = 0; k < length; k++)
                blend_pixel(canvas, x + k, y + dy, 245, 232, 207, alpha);
        }
    }

    /* Seigaiha wave arcs on the right. */
    for (int row = 0; row < 4; row++) {
        int cy = 20 + row * 28;

        for (int col = 0; col < 7; col++) {
            int cx = 430 + col * 36 + ((row % 2) ? 18 : 0);

            draw_arc(canvas, cx, cy, 18, 246, 228, 195, 48);
            draw_arc(canvas, cx, cy, 13, 246, 228, 195, 48);
            draw_arc(canvas, cx, cy, 8, 246, 228, 195, 48);
            draw_arc(canvas, cx, cy, 3, 246, 228, 195, 48);
        }
    }

    /* Teal ink wash over the left side for title contrast. */
    for (int x = 0; x < OVERLAY_W; x++) {
        float t = (float)x / (float)(OVERLAY_W - 1);
        float r, g, b, alpha;

        if (t <= 0.6f) {
            float k = t / 0.6f;

            r = 18.0f + (25.0f - 18.0f) * k;
            g = 35.0f + (52.0f - 35.0f) * k;
            b = 48.0f + (62.0f - 48.0f) * k;
        } else {
            r = 25.0f;
            g = 52.0f;
            b = 62.0f;
        }
        if (t <= 0.5f)
            alpha = 160.0f + (140.0f - 160.0f) * (t / 0.5f);
        else if (t < 0.72f)
            alpha = 140.0f * (1.0f - (t - 0.5f) / 0.22f);
        else
            alpha = 0.0f;
        if (alpha <= 0.0f)
            continue;
        for (int y = 0; y < OVERLAY_H; y++)
            blend_pixel(canvas, x, y, (int)(r + 0.5f), (int)(g + 0.5f), (int)(b + 0.5f),
                        (int)(alpha + 0.5f));
    }

    /* Fine outer rule. */
    for (int x = 5; x <= OVERLAY_W - 6; x++) {
        blend_pixel(canvas, x, 5, 242, 224, 190, 65);
        blend_pixel(canvas, x, OVERLAY_H - 6, 242, 224, 190, 65);
    }
    for (int y = 5; y <= OVERLAY_H - 6; y++) {
        blend_pixel(canvas, 5, y, 242, 224, 190, 65);
        blend_pixel(canvas, OVERLAY_W - 6, y, 242, 224, 190, 65);
    }
}

static float rounded_box_sdf(float x, float y, float left, float top, float right, float bottom,
                             float radius)
{
    float cx = (left + right) * 0.5f;
    float cy = (top + bottom) * 0.5f;
    float hw = (right - left) * 0.5f - radius;
    float hh = (bottom - top) * 0.5f - radius;
    float qx = fabsf(x - cx) - hw;
    float qy = fabsf(y - cy) - hh;
    float ox = qx > 0.0f ? qx : 0.0f;
    float oy = qy > 0.0f ? qy : 0.0f;
    float m = qx > qy ? qx : qy;

    return sqrtf(ox * ox + oy * oy) + (m < 0.0f ? m : 0.0f) - radius;
}

static void draw_round_rect(uint8_t *canvas, float left, float top, float right, float bottom,
                            float radius, bool ring, float thickness, int r, int g, int b,
                            int alpha)
{
    int x0 = (int)floorf(left) - 1;
    int y0 = (int)floorf(top) - 1;
    int x1 = (int)ceilf(right) + 1;
    int y1 = (int)ceilf(bottom) + 1;

    if (x0 < 0)
        x0 = 0;
    if (y0 < 0)
        y0 = 0;
    if (x1 > OVERLAY_W)
        x1 = OVERLAY_W;
    if (y1 > OVERLAY_H)
        y1 = OVERLAY_H;

    for (int py = y0; py < y1; py++) {
        for (int px = x0; px < x1; px++) {
            int cover = 0;

            for (int sy = 0; sy < 4; sy++) {
                for (int sx = 0; sx < 4; sx++) {
                    float x = (float)px + ((float)sx + 0.5f) * 0.25f;
                    float y = (float)py + ((float)sy + 0.5f) * 0.25f;
                    float d = rounded_box_sdf(x, y, left, top, right, bottom, radius);

                    if (ring) {
                        if (d <= 0.0f && d >= -thickness)
                            cover++;
                    } else if (d <= 0.0f) {
                        cover++;
                    }
                }
            }
            if (cover)
                blend_pixel(canvas, px, py, r, g, b, (alpha * cover + 8) / 16);
        }
    }
}

static void composite_icon(uint8_t *canvas, const uint8_t *icon, int iw, int ih, int x, int y,
                           int size)
{
    for (int dy = 0; dy < size; dy++) {
        float sy0 = (float)dy * (float)ih / (float)size;
        float sy1 = (float)(dy + 1) * (float)ih / (float)size;
        int yy0 = (int)floorf(sy0);
        int yy1 = (int)ceilf(sy1) - 1;

        for (int dx = 0; dx < size; dx++) {
            float sx0 = (float)dx * (float)iw / (float)size;
            float sx1 = (float)(dx + 1) * (float)iw / (float)size;
            int xx0 = (int)floorf(sx0);
            int xx1 = (int)ceilf(sx1) - 1;
            float pr = 0.0f, pg = 0.0f, pb = 0.0f, pa = 0.0f, total = 0.0f;
            float alpha;

            for (int sy = yy0; sy <= yy1; sy++) {
                float top = (float)sy, bottom = (float)(sy + 1);
                float wy = (sy1 < bottom ? sy1 : bottom) - (sy0 > top ? sy0 : top);

                if (wy <= 0.0f || sy < 0 || sy >= ih)
                    continue;
                for (int sx = xx0; sx <= xx1; sx++) {
                    float left = (float)sx, right = (float)(sx + 1);
                    float wx = (sx1 < right ? sx1 : right) - (sx0 > left ? sx0 : left);
                    const uint8_t *p;
                    float weight;

                    if (wx <= 0.0f || sx < 0 || sx >= iw)
                        continue;
                    weight = wx * wy;
                    p = icon + ((size_t)sy * (size_t)iw + (size_t)sx) * 4;
                    pr += (float)p[0] * (float)p[3] * weight;
                    pg += (float)p[1] * (float)p[3] * weight;
                    pb += (float)p[2] * (float)p[3] * weight;
                    pa += (float)p[3] * weight;
                    total += weight;
                }
            }
            if (total <= 0.0f || pa <= 0.0f)
                continue;
            alpha = pa / (total * 255.0f);
            blend_pixel(canvas, x + dx, y + dy, (int)(pr / pa + 0.5f), (int)(pg / pa + 0.5f),
                        (int)(pb / pa + 0.5f), (int)(alpha * 255.0f + 0.5f));
        }
    }
}

static uint32_t utf8_next(const unsigned char **cursor)
{
    const unsigned char *s = *cursor;
    uint32_t cp;

    if (*s < 0x80) {
        *cursor = s + 1;
        return *s;
    }
    if ((*s & 0xE0) == 0xC0 && s[1]) {
        cp = ((uint32_t)(s[0] & 0x1F) << 6) | (uint32_t)(s[1] & 0x3F);
        *cursor = s + 2;
        if (cp >= 0x80)
            return cp;
        *cursor = s + 1;
        return '?';
    }
    if ((*s & 0xF0) == 0xE0 && s[1] && s[2]) {
        cp = ((uint32_t)(s[0] & 0x0F) << 12) | ((uint32_t)(s[1] & 0x3F) << 6) |
             (uint32_t)(s[2] & 0x3F);
        *cursor = s + 3;
        if (cp >= 0x800)
            return cp;
        *cursor = s + 1;
        return '?';
    }
    if ((*s & 0xF8) == 0xF0 && s[1] && s[2] && s[3]) {
        cp = ((uint32_t)(s[0] & 0x07) << 18) | ((uint32_t)(s[1] & 0x3F) << 12) |
             ((uint32_t)(s[2] & 0x3F) << 6) | (uint32_t)(s[3] & 0x3F);
        *cursor = s + 4;
        if (cp >= 0x10000)
            return cp;
        *cursor = s + 1;
        return '?';
    }
    *cursor = s + 1;
    return '?';
}

static int glyph_for(stbtt_fontinfo *font, uint32_t cp)
{
    int glyph = stbtt_FindGlyphIndex(font, (int)cp);

    if (!glyph)
        glyph = stbtt_FindGlyphIndex(font, '?');
    return glyph;
}

static float measure_title(stbtt_fontinfo *font, const char *text, float size)
{
    float scale = stbtt_ScaleForMappingEmToPixels(font, size);
    float x = 0.0f;
    int previous = 0;
    const unsigned char *p = (const unsigned char *)text;

    while (*p) {
        uint32_t cp = utf8_next(&p);
        int glyph = glyph_for(font, cp);
        int advance = 0, bearing = 0;

        if (previous)
            x += (float)stbtt_GetGlyphKernAdvance(font, previous, glyph) * scale;
        stbtt_GetGlyphHMetrics(font, glyph, &advance, &bearing);
        x += (float)advance * scale;
        previous = glyph;
    }
    return x;
}

static void draw_title(uint8_t *canvas, stbtt_fontinfo *font, const char *text, float size,
                       float start_x, float center_y, int r, int g, int b, int alpha)
{
    float scale = stbtt_ScaleForMappingEmToPixels(font, size);
    float pen_x = start_x;
    int min_y = INT_MAX, max_y = INT_MIN;
    int previous = 0;
    int baseline;
    const unsigned char *p;

    for (p = (const unsigned char *)text; *p;) {
        uint32_t cp = utf8_next(&p);
        int glyph = glyph_for(font, cp);
        int x0, y0, x1, y1;

        stbtt_GetGlyphBitmapBox(font, glyph, scale, scale, &x0, &y0, &x1, &y1);
        if (x1 > x0 && y1 > y0) {
            if (y0 < min_y)
                min_y = y0;
            if (y1 > max_y)
                max_y = y1;
        }
    }
    if (min_y == INT_MAX || max_y == INT_MIN)
        return;
    baseline = (int)lroundf(center_y - ((float)min_y + (float)max_y) * 0.5f);

    p = (const unsigned char *)text;
    while (*p) {
        uint32_t cp = utf8_next(&p);
        int glyph = glyph_for(font, cp);
        int advance = 0, bearing = 0;
        int gw = 0, gh = 0, xoff = 0, yoff = 0;
        unsigned char *bitmap;

        if (previous)
            pen_x += (float)stbtt_GetGlyphKernAdvance(font, previous, glyph) * scale;
        stbtt_GetGlyphHMetrics(font, glyph, &advance, &bearing);
        bitmap = stbtt_GetGlyphBitmap(font, scale, scale, glyph, &gw, &gh, &xoff, &yoff);
        if (bitmap) {
            int gx = (int)lroundf(pen_x) + xoff;
            int gy = baseline + yoff;

            for (int row = 0; row < gh; row++) {
                for (int col = 0; col < gw; col++) {
                    unsigned cover = bitmap[(size_t)row * (size_t)gw + (size_t)col];

                    if (cover)
                        blend_pixel(canvas, gx + col, gy + row, r, g, b,
                                    (alpha * (int)cover + 127) / 255);
                }
            }
            stbtt_FreeBitmap(bitmap, NULL);
        }
        pen_x += (float)advance * scale;
        previous = glyph;
    }
}

static bool build_modern_banner(const char *exe_path, const char **reason)
{
    char game_dir[PATH_MAX];
    char path[PATH_MAX];
    char title[128];
    const char *base = strrchr(exe_path, '/');
    size_t dir_len;
    LoadedArt art;
    int icon_w = 0, icon_h = 0;
    uint8_t *icon;
    stbtt_fontinfo font;
    float title_size = 30.0f;
    float width;

    base = base ? base + 1 : exe_path;
    if (strcasecmp(base, "eboot.bin") != 0) {
        *reason = "the title path is not an eboot.bin";
        return false;
    }
    dir_len = (size_t)(base - exe_path);
    if (dir_len == 0) {
        snprintf(game_dir, sizeof(game_dir), "/");
    } else {
        while (dir_len > 1 && exe_path[dir_len - 1] == '/')
            dir_len--;
        if (dir_len >= sizeof(game_dir)) {
            *reason = "the title directory path is too long";
            return false;
        }
        memcpy(game_dir, exe_path, dir_len);
        game_dir[dir_len] = '\0';
    }

    if (!join_path(path, sizeof(path), game_dir, "sce_sys/param.sfo") ||
        !read_sfo_title(path, title, sizeof(title))) {
        *reason = "param.sfo has no readable title";
        return false;
    }

    if (!join_path(path, sizeof(path), game_dir, "sce_sys/icon0.png"))
        icon = NULL;
    else
        icon = load_image(path, &icon_w, &icon_h, 4);
    if (!icon) {
        *reason = "icon0.png is missing or unreadable";
        return false;
    }

    art = load_background(game_dir);
    if (!art.pixels) {
        stbi_image_free(icon);
        *reason = "no readable livearea background or pic0.png";
        return false;
    }

    if (!stbtt_InitFont(&font, v2n_serif_font, stbtt_GetFontOffsetForIndex(v2n_serif_font, 0))) {
        stbi_image_free(icon);
        stbi_image_free(art.pixels);
        *reason = "the embedded title font could not be loaded";
        return false;
    }

    draw_ukiyoe_background(g_modern_banner.bytes, art.pixels, art.width, art.height);
    stbi_image_free(art.pixels);

    /* Vermilion frame, cream tile, title icon. */
    draw_round_rect(g_modern_banner.bytes, 24.0f, 17.0f, 106.0f, 99.0f, 4.0f, true, 3.0f, 190, 62, 40,
                    245);
    draw_round_rect(g_modern_banner.bytes, 27.0f, 20.0f, 103.0f, 96.0f, 1.0f, false, 0.0f, 243, 228, 196,
                    255);
    draw_round_rect(g_modern_banner.bytes, 27.0f, 20.0f, 103.0f, 96.0f, 1.0f, true, 2.0f, 245, 226, 191,
                    255);
    composite_icon(g_modern_banner.bytes, icon, icon_w, icon_h, 32, 25, 65);
    stbi_image_free(icon);

    width = measure_title(&font, title, title_size);
    if (width > (float)(OVERLAY_W - 127 - 24))
        title_size *= (float)(OVERLAY_W - 127 - 24) / width;
    if (title_size < 12.0f)
        title_size = 12.0f;
    draw_title(g_modern_banner.bytes, &font, title, title_size, 129.0f, 60.0f, 24, 34, 50, 210);
    draw_title(g_modern_banner.bytes, &font, title, title_size, 127.0f, 57.0f, 246, 233, 206, 255);

    for (int y = 78; y <= 80; y++)
        for (int x = 129; x <= 210; x++)
            blend_pixel(g_modern_banner.bytes, x, y, 195, 66, 42, 235);

    return true;
}

void v2n_overlay_init(const char *exe_path)
{
    const char *reason = NULL;

    g_mode = parse_mode();
    g_mode_loaded = true;
    g_modern_valid = false;

    if (g_mode != V2N_OVERLAY_MODERN)
        return;
    if (!exe_path || !build_modern_banner(exe_path, &reason)) {
        fprintf(stderr, "vita2native: modern overlay unavailable (%s); using default border\n",
                reason ? reason : "no title path");
        g_mode = V2N_OVERLAY_DEFAULT;
        return;
    }
    g_modern_valid = true;
}

const uint32_t *v2n_overlay_modern_image(int *width, int *height)
{
    if (v2n_overlay_mode() != V2N_OVERLAY_MODERN || !g_modern_valid)
        return NULL;
    if (width)
        *width = OVERLAY_W;
    if (height)
        *height = OVERLAY_H;
    return g_modern_banner.words;
}
