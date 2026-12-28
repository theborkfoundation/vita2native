/*
 * Stats overlay.
 *
 * A compact monochrome key/value readout in the launcher's 640x117 bottom
 * overlay area (and a 232x105 pane for headless framebuffer captures). Keys
 * are tinted grey by group, values are near-white. Text is rasterized from the
 * embedded JetBrains Mono Nerd Font at 10 px (the CSS em size) with 4x
 * supersampling and box-filtered alpha for crisp, smooth small-size glyphs.
 */
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "modules/fps_overlay.h"
#include "overlay.h"
#include "v2n_stats_font.h"
#include "v2n_stats_bold_font.h"

#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"

#define BANNER_WIDTH  640
#define BANNER_HEIGHT 117
#define PANEL_WIDTH   232
#define PANEL_HEIGHT  105
#define PANEL_MARGIN  8
#define STATS_FONT_PX 10.0f
#define STATS_LINE_H  10
#define STATS_ROW_GAP 4
#define STATS_COL_PAD 16
#define STATS_KV_GAP  6

typedef struct {
    uint8_t r, g, b;
} StatsColor;

static const StatsColor COLOR_BG = { 0, 0, 0 };
static const StatsColor COLOR_DIV = { 38, 38, 38 };
static const StatsColor COLOR_VALUE = { 250, 250, 250 };
static const StatsColor COLOR_HW = { 157, 177, 198 };
static const StatsColor COLOR_CORE = { 200, 200, 194 };
static const StatsColor COLOR_SPLIT = { 196, 179, 164 };
static const StatsColor COLOR_DISP = { 181, 174, 199 };
static const StatsColor COLOR_OTHER = { 163, 191, 180 };

typedef struct {
    const StatsColor *key;
    const char *label;
    char value[40];
} StatsPair;

static StatsOverlaySample g_sample;
static bool g_has_sample;
static bool g_image_dirty = true;
static unsigned int g_image_serial;

static stbtt_fontinfo g_font_regular;
static stbtt_fontinfo g_font_bold;
static float g_font_scale;
static float g_font_scale_bold;
static float g_font_ascent;
static float g_font_descent;
static int g_font_baseline;
static bool g_fonts_ready;
static bool g_fonts_failed;

typedef struct {
    int bold;
    int codepoint;
    int w, h, xoff, yoff, adv;
    unsigned char *bitmap;
} StatsGlyph;

static StatsGlyph g_glyphs[512];
static unsigned int g_glyph_count;

bool fps_overlay_enabled(void)
{
    return v2n_overlay_mode() == V2N_OVERLAY_STATS;
}

void fps_overlay_update(const StatsOverlaySample *sample)
{
    if (!fps_overlay_enabled() || !sample)
        return;

    g_sample = *sample;
    g_has_sample = true;
    g_image_dirty = true;
}

static uint32_t rgb_pixel(StatsColor c)
{
    /* A8B8G8R8 little-endian word: R in the low byte. */
    return 0xFF000000u | ((uint32_t)c.b << 16) | ((uint32_t)c.g << 8) | c.r;
}

static void put_pixel(uint32_t *pixels, int width, int height, int pitch, int x, int y,
                      StatsColor c)
{
    if (x < 0 || y < 0 || x >= width || y >= height)
        return;
    pixels[(size_t)y * (size_t)pitch + x] = rgb_pixel(c);
}

static void blend_pixel(uint32_t *pixels, int width, int height, int pitch, int x, int y,
                        StatsColor c, int alpha)
{
    uint32_t *dst;
    uint32_t old;
    int dr, dg, db;

    if (alpha <= 0 || x < 0 || y < 0 || x >= width || y >= height)
        return;

    dst = &pixels[(size_t)y * (size_t)pitch + x];
    old = *dst;
    dr = (int)(old & 0xFF);
    dg = (int)((old >> 8) & 0xFF);
    db = (int)((old >> 16) & 0xFF);

    dr = (dr * (255 - alpha) + c.r * alpha) / 255;
    dg = (dg * (255 - alpha) + c.g * alpha) / 255;
    db = (db * (255 - alpha) + c.b * alpha) / 255;

    *dst = 0xFF000000u | ((uint32_t)db << 16) | ((uint32_t)dg << 8) | (uint32_t)dr;
}

static void fill_rect_solid(uint32_t *pixels, int width, int height, int pitch, int x, int y,
                            int w, int h, StatsColor c)
{
    for (int row = 0; row < h; row++)
        for (int col = 0; col < w; col++)
            put_pixel(pixels, width, height, pitch, x + col, y + row, c);
}

static void fill_rect_alpha(uint32_t *pixels, int width, int height, int pitch, int x, int y,
                            int w, int h, StatsColor c, int alpha)
{
    for (int row = 0; row < h; row++)
        for (int col = 0; col < w; col++)
            blend_pixel(pixels, width, height, pitch, x + col, y + row, c, alpha);
}

static bool fonts_init(void)
{
    if (g_fonts_ready)
        return true;
    if (g_fonts_failed)
        return false;

    if (!stbtt_InitFont(&g_font_regular, v2n_stats_font,
                        stbtt_GetFontOffsetForIndex(v2n_stats_font, 0)) ||
        !stbtt_InitFont(&g_font_bold, v2n_stats_bold_font,
                        stbtt_GetFontOffsetForIndex(v2n_stats_bold_font, 0))) {
        g_fonts_failed = true;
        return false;
    }

    g_font_scale = stbtt_ScaleForMappingEmToPixels(&g_font_regular, STATS_FONT_PX);
    g_font_scale_bold = stbtt_ScaleForMappingEmToPixels(&g_font_bold, STATS_FONT_PX);
    {
        int ascent = 0, descent = 0, line_gap = 0;
        stbtt_GetFontVMetrics(&g_font_regular, &ascent, &descent, &line_gap);
        g_font_ascent = (float)ascent * g_font_scale;
        g_font_descent = (float)descent * g_font_scale;
        g_font_baseline =
            (int)(((float)STATS_LINE_H + g_font_ascent + g_font_descent) * 0.5f + 0.5f);
    }
    g_fonts_ready = true;
    return true;
}

static int utf8_next(const unsigned char **text)
{
    const unsigned char *p = *text;
    int cp;

    if (*p < 0x80) {
        cp = *p++;
    } else if ((*p & 0xe0) == 0xc0) {
        cp = ((*p & 0x1f) << 6) | (p[1] & 0x3f);
        p += 2;
    } else if ((*p & 0xf0) == 0xe0) {
        cp = ((*p & 0x0f) << 12) | ((p[1] & 0x3f) << 6) | (p[2] & 0x3f);
        p += 3;
    } else if ((*p & 0xf8) == 0xf0) {
        cp = ((*p & 0x07) << 18) | ((p[1] & 0x3f) << 12) | ((p[2] & 0x3f) << 6) |
             (p[3] & 0x3f);
        p += 4;
    } else {
        cp = '?';
        p++;
    }
    *text = p;
    return cp;
}

#define STATS_SUPERSAMPLE 4

static int floor_div(int value, int divisor)
{
    int q = value / divisor;
    int r = value % divisor;

    if (r != 0 && value < 0)
        q--;
    return q;
}

static int ceil_div(int value, int divisor)
{
    return -floor_div(-value, divisor);
}

static unsigned char *rasterize_glyph(stbtt_fontinfo *font, int codepoint, float scale,
                                      int *out_w, int *out_h, int *out_xoff, int *out_yoff)
{
    const int ss = STATS_SUPERSAMPLE;
    float hi_scale = scale * (float)ss;
    int hi_w = 0, hi_h = 0, hi_xoff = 0, hi_yoff = 0;
    unsigned char *hi;
    int log_x0, log_y0, log_x1, log_y1;
    int w, h;
    unsigned char *bitmap;

    hi = stbtt_GetCodepointBitmap(font, hi_scale, hi_scale, codepoint, &hi_w, &hi_h, &hi_xoff,
                                  &hi_yoff);
    if (!hi || hi_w <= 0 || hi_h <= 0) {
        if (hi)
            stbtt_FreeBitmap(hi, NULL);
        return NULL;
    }

    log_x0 = floor_div(hi_xoff, ss);
    log_y0 = floor_div(hi_yoff, ss);
    log_x1 = ceil_div(hi_xoff + hi_w, ss);
    log_y1 = ceil_div(hi_yoff + hi_h, ss);
    w = log_x1 - log_x0;
    h = log_y1 - log_y0;
    bitmap = calloc((size_t)w * (size_t)h, 1);
    if (bitmap) {
        for (int y = 0; y < h; y++) {
            int sy0 = (log_y0 + y) * ss - hi_yoff;

            for (int x = 0; x < w; x++) {
                int sx0 = (log_x0 + x) * ss - hi_xoff;
                int sum = 0;

                for (int dy = 0; dy < ss; dy++) {
                    int sy = sy0 + dy;

                    if (sy < 0 || sy >= hi_h)
                        continue;
                    for (int dx = 0; dx < ss; dx++) {
                        int sx = sx0 + dx;

                        if (sx >= 0 && sx < hi_w)
                            sum += hi[(size_t)sy * (size_t)hi_w + (size_t)sx];
                    }
                }
                {
                    int coverage = (sum + (ss * ss) / 2) / (ss * ss);
                    /* Unhinted 10 px stems fade between pixels; a mild
                       gamma/contrast lift keeps them crisp on black. */
                    double value = pow((double)coverage / 255.0, 0.78);
                    int alpha;

                    value = (value - 0.04) / (0.72 - 0.04);
                    if (value < 0.0)
                        value = 0.0;
                    if (value > 1.0)
                        value = 1.0;
                    alpha = (int)(value * 255.0 + 0.5);
                    bitmap[(size_t)y * (size_t)w + (size_t)x] = (unsigned char)alpha;
                }
            }
        }
    }
    stbtt_FreeBitmap(hi, NULL);
    if (!bitmap)
        return NULL;
    *out_w = w;
    *out_h = h;
    *out_xoff = log_x0;
    *out_yoff = log_y0;
    return bitmap;
}

static StatsGlyph *glyph_get(int bold, int codepoint)
{
    stbtt_fontinfo *font = bold ? &g_font_bold : &g_font_regular;

    for (unsigned int i = 0; i < g_glyph_count; i++) {
        if (g_glyphs[i].bold == bold && g_glyphs[i].codepoint == codepoint)
            return &g_glyphs[i];
    }
    if (g_glyph_count >= sizeof(g_glyphs) / sizeof(g_glyphs[0]))
        return NULL;

    StatsGlyph *glyph = &g_glyphs[g_glyph_count++];
    memset(glyph, 0, sizeof(*glyph));
    glyph->bold = bold;
    glyph->codepoint = codepoint;

    int advance = 0, lsb = 0;
    float scale = bold ? g_font_scale_bold : g_font_scale;
    stbtt_GetCodepointHMetrics(font, codepoint, &advance, &lsb);
    glyph->adv = (int)((float)advance * scale + 0.5f);
    if (codepoint != ' ') {
        glyph->bitmap = rasterize_glyph(font, codepoint, scale, &glyph->w, &glyph->h,
                                        &glyph->xoff, &glyph->yoff);
    }
    return glyph;
}

static int text_width(const char *text, int bold)
{
    int width = 0;
    const unsigned char *p = (const unsigned char *)text;

    while (*p) {
        StatsGlyph *glyph = glyph_get(bold, utf8_next(&p));
        if (!glyph)
            break;
        width += glyph->adv;
    }
    return width;
}

static void draw_text(uint32_t *pixels, int width, int height, int pitch, int x, int y_top,
                      const char *text, StatsColor color, int bold)
{
    int baseline = y_top + g_font_baseline;
    int pen = x;
    const unsigned char *p = (const unsigned char *)text;

    while (*p) {
        StatsGlyph *glyph = glyph_get(bold, utf8_next(&p));
        if (!glyph)
            break;
        if (glyph->bitmap) {
            for (int gy = 0; gy < glyph->h; gy++) {
                for (int gx = 0; gx < glyph->w; gx++) {
                    unsigned char alpha = glyph->bitmap[(size_t)gy * (size_t)glyph->w + gx];
                    if (alpha)
                        blend_pixel(pixels, width, height, pitch, pen + glyph->xoff + gx,
                                    baseline + glyph->yoff + gy, color, alpha);
                }
            }
        }
        pen += glyph->adv;
    }
}

static void draw_pair(uint32_t *pixels, int width, int height, int pitch, int x, int y_top,
                      const StatsPair *pair)
{
    draw_text(pixels, width, height, pitch, x, y_top, pair->label, *pair->key, 0);
    draw_text(pixels, width, height, pitch, x + text_width(pair->label, 0) + STATS_KV_GAP, y_top,
              pair->value, COLOR_VALUE, 1);
}

static void format_count(char *buf, size_t size, unsigned int count)
{
    if (count >= 1000000u)
        snprintf(buf, size, "%.1fM", (double)count / 1e6);
    else if (count >= 10000u)
        snprintf(buf, size, "%.0fk", (double)count / 1e3);
    else if (count >= 1000u)
        snprintf(buf, size, "%.1fk", (double)count / 1e3);
    else
        snprintf(buf, size, "%u", count);
}

static void format_hardware_values(char *cpu, size_t cpu_size, char *gpu, size_t gpu_size,
                                   char *mem, size_t mem_size, char *temp, size_t temp_size)
{
    char pct[16], mhz[24];

    if (!g_has_sample) {
        snprintf(cpu, cpu_size, "--");
        snprintf(gpu, gpu_size, "--");
        snprintf(mem, mem_size, "--");
        snprintf(temp, temp_size, "--");
        return;
    }

    snprintf(pct, sizeof(pct), "%.0f%%", g_sample.cpu_pct);
    if (g_sample.cpu_mhz)
        snprintf(mhz, sizeof(mhz), "%uMHz", g_sample.cpu_mhz);
    else
        snprintf(mhz, sizeof(mhz), "--");
    snprintf(cpu, cpu_size, "%s %s", pct, mhz);

    if (g_sample.gpu_pct >= 0)
        snprintf(pct, sizeof(pct), "%d%%", g_sample.gpu_pct);
    else
        snprintf(pct, sizeof(pct), "--%%");
    if (g_sample.gpu_mhz)
        snprintf(mhz, sizeof(mhz), "%uMHz", g_sample.gpu_mhz);
    else
        snprintf(mhz, sizeof(mhz), "--");
    snprintf(gpu, gpu_size, "%s %s", pct, mhz);

    if (g_sample.memory_mhz)
        snprintf(mhz, sizeof(mhz), "%.1fGHz", (double)g_sample.memory_mhz / 1000.0);
    else
        snprintf(mhz, sizeof(mhz), "--");
    if (g_sample.memory_pct <= 100u)
        snprintf(pct, sizeof(pct), "%u%%", g_sample.memory_pct);
    else
        snprintf(pct, sizeof(pct), "--%%");
    snprintf(mem, mem_size, "%s %s", pct, mhz);

    if (g_sample.temp_c >= 0)
        snprintf(temp, temp_size, "%d\xC2\xB0" "C", g_sample.temp_c);
    else
        snprintf(temp, temp_size, "--\xC2\xB0" "C");
}

static void render_banner(uint32_t *pixels)
{
    StatsPair col1[7], col2[7], col3[8];
    char cpu[40], gpu[40], mem[40], temp[40], vertices[24];

    format_hardware_values(cpu, sizeof(cpu), gpu, sizeof(gpu), mem, sizeof(mem), temp,
                           sizeof(temp));

    col1[0] = (StatsPair){ &COLOR_HW, "CPU", "" };
    snprintf(col1[0].value, sizeof(col1[0].value), "%s", cpu);
    col1[1] = (StatsPair){ &COLOR_HW, "GPU", "" };
    snprintf(col1[1].value, sizeof(col1[1].value), "%s", gpu);
    col1[2] = (StatsPair){ &COLOR_HW, "MEM", "" };
    snprintf(col1[2].value, sizeof(col1[2].value), "%s", mem);
    col1[3] = (StatsPair){ &COLOR_HW, "TEMP", "" };
    snprintf(col1[3].value, sizeof(col1[3].value), "%s", temp);

    col1[4] = (StatsPair){ &COLOR_CORE, "FPS", "" };
    col1[5] = (StatsPair){ &COLOR_CORE, "FRAME", "" };
    col1[6] = (StatsPair){ &COLOR_CORE, "P99", "" };
    if (g_has_sample) {
        snprintf(col1[4].value, sizeof(col1[4].value), "%.1f", g_sample.fps);
        snprintf(col1[5].value, sizeof(col1[5].value), "%.1fms", g_sample.total_ms);
        snprintf(col1[6].value, sizeof(col1[6].value), "%.1fms", g_sample.p99_ms);
    } else {
        snprintf(col1[4].value, sizeof(col1[4].value), "--");
        snprintf(col1[5].value, sizeof(col1[5].value), "--");
        snprintf(col1[6].value, sizeof(col1[6].value), "--");
    }

    col2[0] = (StatsPair){ &COLOR_SPLIT, "GUEST", "" };
    col2[1] = (StatsPair){ &COLOR_SPLIT, "DRAW", "" };
    col2[2] = (StatsPair){ &COLOR_SPLIT, "END", "" };
    col2[3] = (StatsPair){ &COLOR_SPLIT, "PRESENT", "" };
    col2[4] = (StatsPair){ &COLOR_SPLIT, "VBLANK", "" };
    col2[5] = (StatsPair){ &COLOR_DISP, "RES", "" };
    col2[6] = (StatsPair){ &COLOR_DISP, "PATH", "" };
    if (g_has_sample) {
        snprintf(col2[0].value, sizeof(col2[0].value), "%.1fms", g_sample.guest_ms);
        snprintf(col2[1].value, sizeof(col2[1].value), "%.1fms", g_sample.draw_ms);
        snprintf(col2[2].value, sizeof(col2[2].value), "%.1fms", g_sample.end_ms);
        snprintf(col2[3].value, sizeof(col2[3].value), "%.1fms", g_sample.present_ms);
        snprintf(col2[4].value, sizeof(col2[4].value), "%.1fms", g_sample.vblank_ms);
        snprintf(col2[5].value, sizeof(col2[5].value), "%dx%d", g_sample.width, g_sample.height);
        snprintf(col2[6].value, sizeof(col2[6].value), "%s",
                 g_sample.direct_present ? "GL" : "FB");
    } else {
        for (int i = 0; i < 7; i++)
            snprintf(col2[i].value, sizeof(col2[i].value), "--");
    }

    col3[0] = (StatsPair){ &COLOR_OTHER, "SCENES", "" };
    col3[1] = (StatsPair){ &COLOR_OTHER, "GL DRAW", "" };
    col3[2] = (StatsPair){ &COLOR_OTHER, "VITA DRAW", "" };
    col3[3] = (StatsPair){ &COLOR_OTHER, "VTX", "" };
    col3[4] = (StatsPair){ &COLOR_OTHER, "TEX", "" };
    col3[5] = (StatsPair){ &COLOR_OTHER, "SLOTS", "" };
    col3[6] = (StatsPair){ &COLOR_OTHER, "HIT", "" };
    col3[7] = (StatsPair){ &COLOR_OTHER, "SKIP/IDLE", "" };
    if (g_has_sample) {
        snprintf(col3[0].value, sizeof(col3[0].value), "%u", g_sample.scenes);
        snprintf(col3[1].value, sizeof(col3[1].value), "%u", g_sample.gl_draws);
        snprintf(col3[2].value, sizeof(col3[2].value), "%u", g_sample.vita_draws);
        format_count(vertices, sizeof(vertices), g_sample.vertices);
        snprintf(col3[3].value, sizeof(col3[3].value), "%s", vertices);
        snprintf(col3[4].value, sizeof(col3[4].value), "%u/%uMB", g_sample.tex_used_mb,
                 g_sample.tex_budget_mb);
        snprintf(col3[5].value, sizeof(col3[5].value), "%u/%u", g_sample.tex_slots_used,
                 g_sample.tex_slots_total);
        snprintf(col3[6].value, sizeof(col3[6].value), "%.0f%%", g_sample.tex_hit_pct);
        snprintf(col3[7].value, sizeof(col3[7].value), "%u/%u", g_sample.skipped, g_sample.idle);
    } else {
        for (int i = 0; i < 8; i++)
            snprintf(col3[i].value, sizeof(col3[i].value), "--");
    }

    fill_rect_solid(pixels, BANNER_WIDTH, BANNER_HEIGHT, BANNER_WIDTH, 0, 0, BANNER_WIDTH,
                    BANNER_HEIGHT, COLOR_BG);
    for (int y = 0; y < BANNER_HEIGHT; y++) {
        put_pixel(pixels, BANNER_WIDTH, BANNER_HEIGHT, BANNER_WIDTH, 213, y, COLOR_DIV);
        put_pixel(pixels, BANNER_WIDTH, BANNER_HEIGHT, BANNER_WIDTH, 426, y, COLOR_DIV);
    }

    {
        const StatsPair *cols[3] = { col1, col2, col3 };
        const int counts[3] = { 7, 7, 8 };
        const int xs[3] = { STATS_COL_PAD, 213 + STATS_COL_PAD, 426 + STATS_COL_PAD };

        for (int col = 0; col < 3; col++) {
            int total = counts[col] * STATS_LINE_H + (counts[col] - 1) * STATS_ROW_GAP;
            int top = (BANNER_HEIGHT - total) / 2;

            for (int row = 0; row < counts[col]; row++)
                draw_pair(pixels, BANNER_WIDTH, BANNER_HEIGHT, BANNER_WIDTH, xs[col],
                          top + row * (STATS_LINE_H + STATS_ROW_GAP), &cols[col][row]);
        }
    }
}

static void render_panel(uint32_t *pixels, int width, int height, int pitch, int panel_x,
                         int panel_y)
{
    StatsPair pairs[12];
    char cpu[40], gpu[40], mem[40], temp[40];

    format_hardware_values(cpu, sizeof(cpu), gpu, sizeof(gpu), mem, sizeof(mem), temp,
                           sizeof(temp));
    pairs[0] = (StatsPair){ &COLOR_HW, "CPU", "" };
    snprintf(pairs[0].value, sizeof(pairs[0].value), "%s", cpu);
    pairs[1] = (StatsPair){ &COLOR_HW, "GPU", "" };
    snprintf(pairs[1].value, sizeof(pairs[1].value), "%s", gpu);
    pairs[2] = (StatsPair){ &COLOR_HW, "MEM", "" };
    snprintf(pairs[2].value, sizeof(pairs[2].value), "%s", mem);
    pairs[3] = (StatsPair){ &COLOR_HW, "TEMP", "" };
    snprintf(pairs[3].value, sizeof(pairs[3].value), "%s", temp);
    pairs[4] = (StatsPair){ &COLOR_CORE, "FPS", "" };
    pairs[5] = (StatsPair){ &COLOR_CORE, "FRAME", "" };
    pairs[6] = (StatsPair){ &COLOR_CORE, "P99", "" };
    pairs[7] = (StatsPair){ &COLOR_SPLIT, "GUEST", "" };
    pairs[8] = (StatsPair){ &COLOR_SPLIT, "DRAW", "" };
    pairs[9] = (StatsPair){ &COLOR_SPLIT, "END", "" };
    pairs[10] = (StatsPair){ &COLOR_SPLIT, "PRESENT", "" };
    pairs[11] = (StatsPair){ &COLOR_SPLIT, "VBLANK", "" };

    if (g_has_sample) {
        snprintf(pairs[4].value, sizeof(pairs[4].value), "%.1f", g_sample.fps);
        snprintf(pairs[5].value, sizeof(pairs[5].value), "%.1fms", g_sample.total_ms);
        snprintf(pairs[6].value, sizeof(pairs[6].value), "%.1fms", g_sample.p99_ms);
        snprintf(pairs[7].value, sizeof(pairs[7].value), "%.1fms", g_sample.guest_ms);
        snprintf(pairs[8].value, sizeof(pairs[8].value), "%.1fms", g_sample.draw_ms);
        snprintf(pairs[9].value, sizeof(pairs[9].value), "%.1fms", g_sample.end_ms);
        snprintf(pairs[10].value, sizeof(pairs[10].value), "%.1fms", g_sample.present_ms);
        snprintf(pairs[11].value, sizeof(pairs[11].value), "%.1fms", g_sample.vblank_ms);
    } else {
        for (int i = 4; i < 12; i++)
            snprintf(pairs[i].value, sizeof(pairs[i].value), "--");
    }

    fill_rect_alpha(pixels, width, height, pitch, panel_x, panel_y, PANEL_WIDTH, PANEL_HEIGHT,
                    COLOR_BG, 238);
    fill_rect_alpha(pixels, width, height, pitch, panel_x, panel_y, PANEL_WIDTH, 1, COLOR_DIV,
                    255);
    fill_rect_alpha(pixels, width, height, pitch, panel_x, panel_y + PANEL_HEIGHT - 1, PANEL_WIDTH,
                    1, COLOR_DIV, 255);
    fill_rect_alpha(pixels, width, height, pitch, panel_x, panel_y, 1, PANEL_HEIGHT, COLOR_DIV,
                    255);
    fill_rect_alpha(pixels, width, height, pitch, panel_x + PANEL_WIDTH - 1, panel_y, 1,
                    PANEL_HEIGHT, COLOR_DIV, 255);

    for (int i = 0; i < 12; i++) {
        int col = i / 6;
        int row = i % 6;
        int x = panel_x + 8 + col * 110;
        int y = panel_y + (PANEL_HEIGHT - (6 * STATS_LINE_H + 5 * STATS_ROW_GAP)) / 2 +
                row * (STATS_LINE_H + STATS_ROW_GAP);
        draw_pair(pixels, width, height, pitch, x, y, &pairs[i]);
    }
}

void fps_overlay_render(uint32_t *pixels, int width, int height, int pitch)
{
    int panel_x, panel_y;

    if (!fps_overlay_enabled() || !pixels || width <= 0 || height <= 0 || pitch < width)
        return;
    if (!fonts_init())
        return;

    panel_x = width - PANEL_WIDTH - PANEL_MARGIN;
    panel_y = PANEL_MARGIN;
    if (panel_x < 0)
        panel_x = 0;
    if (panel_y + PANEL_HEIGHT > height)
        panel_y = height > PANEL_HEIGHT ? height - PANEL_HEIGHT : 0;

    render_panel(pixels, width, height, pitch, panel_x, panel_y);
}

const uint32_t *fps_overlay_image(int *width, int *height)
{
    static uint32_t image[BANNER_WIDTH * BANNER_HEIGHT];

    if (!fps_overlay_enabled())
        return NULL;
    if (!fonts_init())
        return NULL;

    if (g_image_dirty) {
        render_banner(image);
        g_image_serial++;
        g_image_dirty = false;
    }

    if (width)
        *width = BANNER_WIDTH;
    if (height)
        *height = BANNER_HEIGHT;
    return image;
}

unsigned int fps_overlay_image_serial(void)
{
    return g_image_serial;
}
