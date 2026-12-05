/*
 * Stats debug overlay.
 *
 * A 1 Hz sampled runtime summary and frame timing breakdown, rendered into a
 * separate banner for the presenter. Headless framebuffer captures retain a
 * compact pane because they have no display border.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "modules/fps_overlay.h"
#include "settings.h"
#include "v2n_stats_font.h"

#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"

#define PANEL_WIDTH 232
#define PANEL_HEIGHT 105
#define PANEL_MARGIN 8
#define PANEL_PAD_X 8
#define BAR_WIDTH (PANEL_WIDTH - 2 * PANEL_PAD_X)
#define BAR_HEIGHT 7
#define CHAR_W 5
#define CHAR_H 7
#define CHAR_ADV 6
#define BANNER_WIDTH 640
#define BANNER_HEIGHT 117

static StatsOverlaySample g_sample;
static bool g_has_sample;
static bool g_image_dirty = true;

/*
 * Compact 5x7 monospace ASCII font (columns, LSB = top row).
 * Covers printable ASCII 0x20 (' ') through 0x7E ('~').
 */
static const uint8_t g_font5x7[95][5] = {
    {0x00, 0x00, 0x00, 0x00, 0x00}, /* ' ' */
    {0x00, 0x00, 0x5F, 0x00, 0x00}, /* '!' */
    {0x00, 0x07, 0x00, 0x07, 0x00}, /* '"' */
    {0x14, 0x7F, 0x14, 0x7F, 0x14}, /* '#' */
    {0x24, 0x2A, 0x7F, 0x2A, 0x12}, /* '$' */
    {0x23, 0x13, 0x08, 0x64, 0x62}, /* '%' */
    {0x36, 0x49, 0x55, 0x22, 0x50}, /* '&' */
    {0x00, 0x05, 0x03, 0x00, 0x00}, /* ''' */
    {0x00, 0x1C, 0x22, 0x41, 0x00}, /* '(' */
    {0x00, 0x41, 0x22, 0x1C, 0x00}, /* ')' */
    {0x14, 0x08, 0x3E, 0x08, 0x14}, /* '*' */
    {0x08, 0x08, 0x3E, 0x08, 0x08}, /* '+' */
    {0x00, 0x50, 0x30, 0x00, 0x00}, /* ',' */
    {0x08, 0x08, 0x08, 0x08, 0x08}, /* '-' */
    {0x00, 0x60, 0x60, 0x00, 0x00}, /* '.' */
    {0x20, 0x10, 0x08, 0x04, 0x02}, /* '/' */
    {0x3E, 0x51, 0x49, 0x45, 0x3E}, /* '0' */
    {0x00, 0x42, 0x7F, 0x40, 0x00}, /* '1' */
    {0x42, 0x61, 0x51, 0x49, 0x46}, /* '2' */
    {0x21, 0x41, 0x45, 0x4B, 0x31}, /* '3' */
    {0x18, 0x14, 0x12, 0x7F, 0x10}, /* '4' */
    {0x27, 0x45, 0x45, 0x45, 0x39}, /* '5' */
    {0x3C, 0x4A, 0x49, 0x49, 0x30}, /* '6' */
    {0x01, 0x71, 0x09, 0x05, 0x03}, /* '7' */
    {0x36, 0x49, 0x49, 0x49, 0x36}, /* '8' */
    {0x06, 0x49, 0x49, 0x29, 0x1E}, /* '9' */
    {0x00, 0x36, 0x36, 0x00, 0x00}, /* ':' */
    {0x00, 0x56, 0x36, 0x00, 0x00}, /* ';' */
    {0x08, 0x14, 0x22, 0x41, 0x00}, /* '<' */
    {0x14, 0x14, 0x14, 0x14, 0x14}, /* '=' */
    {0x00, 0x41, 0x22, 0x14, 0x08}, /* '>' */
    {0x02, 0x01, 0x51, 0x09, 0x06}, /* '?' */
    {0x32, 0x49, 0x79, 0x41, 0x3E}, /* '@' */
    {0x7E, 0x11, 0x11, 0x11, 0x7E}, /* 'A' */
    {0x7F, 0x49, 0x49, 0x49, 0x36}, /* 'B' */
    {0x3E, 0x41, 0x41, 0x41, 0x22}, /* 'C' */
    {0x7F, 0x41, 0x41, 0x22, 0x1C}, /* 'D' */
    {0x7F, 0x49, 0x49, 0x49, 0x41}, /* 'E' */
    {0x7F, 0x09, 0x09, 0x09, 0x01}, /* 'F' */
    {0x3E, 0x41, 0x49, 0x49, 0x7A}, /* 'G' */
    {0x7F, 0x08, 0x08, 0x08, 0x7F}, /* 'H' */
    {0x00, 0x41, 0x7F, 0x41, 0x00}, /* 'I' */
    {0x20, 0x40, 0x41, 0x3F, 0x01}, /* 'J' */
    {0x7F, 0x08, 0x14, 0x22, 0x41}, /* 'K' */
    {0x7F, 0x40, 0x40, 0x40, 0x40}, /* 'L' */
    {0x7F, 0x02, 0x0C, 0x02, 0x7F}, /* 'M' */
    {0x7F, 0x04, 0x08, 0x10, 0x7F}, /* 'N' */
    {0x3E, 0x41, 0x41, 0x41, 0x3E}, /* 'O' */
    {0x7F, 0x09, 0x09, 0x09, 0x06}, /* 'P' */
    {0x3E, 0x41, 0x51, 0x21, 0x5E}, /* 'Q' */
    {0x7F, 0x09, 0x19, 0x29, 0x46}, /* 'R' */
    {0x46, 0x49, 0x49, 0x49, 0x31}, /* 'S' */
    {0x01, 0x01, 0x7F, 0x01, 0x01}, /* 'T' */
    {0x3F, 0x40, 0x40, 0x40, 0x3F}, /* 'U' */
    {0x1F, 0x20, 0x40, 0x20, 0x1F}, /* 'V' */
    {0x3F, 0x40, 0x38, 0x40, 0x3F}, /* 'W' */
    {0x63, 0x14, 0x08, 0x14, 0x63}, /* 'X' */
    {0x07, 0x08, 0x70, 0x08, 0x07}, /* 'Y' */
    {0x61, 0x51, 0x49, 0x45, 0x43}, /* 'Z' */
    {0x00, 0x7F, 0x41, 0x41, 0x00}, /* '[' */
    {0x02, 0x04, 0x08, 0x10, 0x20}, /* '\' */
    {0x00, 0x41, 0x41, 0x7F, 0x00}, /* ']' */
    {0x04, 0x02, 0x01, 0x02, 0x04}, /* '^' */
    {0x40, 0x40, 0x40, 0x40, 0x40}, /* '_' */
    {0x00, 0x01, 0x02, 0x04, 0x00}, /* '`' */
    {0x20, 0x54, 0x54, 0x54, 0x78}, /* 'a' */
    {0x7F, 0x48, 0x44, 0x44, 0x38}, /* 'b' */
    {0x38, 0x44, 0x44, 0x44, 0x20}, /* 'c' */
    {0x38, 0x44, 0x44, 0x48, 0x7F}, /* 'd' */
    {0x38, 0x54, 0x54, 0x54, 0x18}, /* 'e' */
    {0x08, 0x7E, 0x09, 0x01, 0x02}, /* 'f' */
    {0x0C, 0x52, 0x52, 0x52, 0x3E}, /* 'g' */
    {0x7F, 0x08, 0x04, 0x04, 0x78}, /* 'h' */
    {0x00, 0x44, 0x7D, 0x40, 0x00}, /* 'i' */
    {0x20, 0x40, 0x44, 0x3D, 0x00}, /* 'j' */
    {0x7F, 0x10, 0x28, 0x44, 0x00}, /* 'k' */
    {0x00, 0x41, 0x7F, 0x40, 0x00}, /* 'l' */
    {0x7C, 0x04, 0x18, 0x04, 0x78}, /* 'm' */
    {0x7C, 0x08, 0x04, 0x04, 0x78}, /* 'n' */
    {0x38, 0x44, 0x44, 0x44, 0x38}, /* 'o' */
    {0x7C, 0x14, 0x14, 0x14, 0x08}, /* 'p' */
    {0x08, 0x14, 0x14, 0x18, 0x7C}, /* 'q' */
    {0x7C, 0x08, 0x04, 0x04, 0x08}, /* 'r' */
    {0x48, 0x54, 0x54, 0x54, 0x20}, /* 's' */
    {0x04, 0x3F, 0x44, 0x40, 0x20}, /* 't' */
    {0x3C, 0x40, 0x40, 0x20, 0x7C}, /* 'u' */
    {0x1C, 0x20, 0x40, 0x20, 0x1C}, /* 'v' */
    {0x3C, 0x40, 0x30, 0x40, 0x3C}, /* 'w' */
    {0x44, 0x28, 0x10, 0x28, 0x44}, /* 'x' */
    {0x0C, 0x50, 0x50, 0x50, 0x3C}, /* 'y' */
    {0x44, 0x64, 0x54, 0x4C, 0x44}, /* 'z' */
    {0x00, 0x08, 0x36, 0x41, 0x00}, /* '{' */
    {0x00, 0x00, 0x7F, 0x00, 0x00}, /* '|' */
    {0x00, 0x41, 0x36, 0x08, 0x00}, /* '}' */
    {0x10, 0x08, 0x08, 0x10, 0x08}, /* '~' */
};

bool fps_overlay_enabled(void)
{
    static int enabled = -1;

    if (enabled < 0)
        enabled = vita2native_env_flag("VITA2NATIVE_DEBUG_STATS_OVERLAY");
    return enabled != 0;
}

void fps_overlay_update(const StatsOverlaySample *sample)
{
    if (!fps_overlay_enabled() || !sample)
        return;

    g_sample = *sample;
    g_has_sample = true;
    g_image_dirty = true;
}

static uint32_t rgb_pixel(uint8_t r, uint8_t g, uint8_t b)
{
    /* A8B8G8R8 little-endian word: R in the low byte. */
    return 0xFF000000u | ((uint32_t)b << 16) | ((uint32_t)g << 8) | r;
}

static void blend_pixel(uint32_t *pixels, int width, int height, int pitch, int x, int y,
                        uint8_t r, uint8_t g, uint8_t b, int alpha)
{
    uint32_t *dst;
    uint32_t old;
    int dr, dg, db;

    if (x < 0 || y < 0 || x >= width || y >= height)
        return;

    dst = &pixels[(size_t)y * (size_t)pitch + x];
    old = *dst;
    dr = (int)(old & 0xFF);
    dg = (int)((old >> 8) & 0xFF);
    db = (int)((old >> 16) & 0xFF);

    dr = (dr * (255 - alpha) + r * alpha) / 255;
    dg = (dg * (255 - alpha) + g * alpha) / 255;
    db = (db * (255 - alpha) + b * alpha) / 255;

    *dst = 0xFF000000u | ((uint32_t)db << 16) | ((uint32_t)dg << 8) | (uint32_t)dr;
}

static void fill_rect(uint32_t *pixels, int width, int height, int pitch, int x, int y, int w,
                      int h, uint8_t r, uint8_t g, uint8_t b, int alpha)
{
    for (int row = 0; row < h; row++) {
        for (int col = 0; col < w; col++)
            blend_pixel(pixels, width, height, pitch, x + col, y + row, r, g, b, alpha);
    }
}

static void fill_solid(uint32_t *pixels, int width, int height, int pitch, int x, int y, int w,
                       int h, uint32_t color)
{
    for (int row = 0; row < h; row++) {
        int py = y + row;

        if (py < 0 || py >= height)
            continue;
        for (int col = 0; col < w; col++) {
            int px = x + col;

            if (px >= 0 && px < width)
                pixels[(size_t)py * (size_t)pitch + px] = color;
        }
    }
}

static void draw_char(uint32_t *pixels, int width, int height, int pitch, int x, int y, char c,
                      uint32_t color)
{
    int glyph = (unsigned char)c;

    if (glyph < 32 || glyph > 126)
        glyph = '?';
    glyph -= 32;

    for (int col = 0; col < CHAR_W; col++) {
        uint8_t bits = g_font5x7[glyph][col];

        for (int row = 0; row < CHAR_H; row++) {
            if (bits & (1u << row)) {
                int px = x + col;
                int py = y + row;

                if (px >= 0 && py >= 0 && px < width && py < height)
                    pixels[(size_t)py * (size_t)pitch + px] = color;
            }
        }
    }
}

static void draw_text(uint32_t *pixels, int width, int height, int pitch, int x, int y,
                      const char *text, uint32_t color)
{
    int cursor = x;

    for (const char *p = text; *p; p++) {
        draw_char(pixels, width, height, pitch, cursor, y, *p, color);
        cursor += CHAR_ADV;
    }
}

static void format_count(char *buf, size_t size, unsigned int count);

static void banner_text(uint32_t *pixels, int x, int y, const char *text, uint32_t color)
{
    enum { ATLAS_WIDTH = 512, ATLAS_HEIGHT = 128 };
    static unsigned char atlas[ATLAS_WIDTH * ATLAS_HEIGHT];
    static stbtt_bakedchar glyphs[95];
    static bool initialized;
    static bool ready;
    float pen_x = (float)x, baseline = (float)y + 14.0f;

    if (!initialized) {
        ready = stbtt_BakeFontBitmap(v2n_stats_font, 0, 16.0f, atlas, ATLAS_WIDTH,
                                     ATLAS_HEIGHT, 32, 95, glyphs) > 0;
        initialized = true;
    }
    if (!ready)
        return;

    for (const unsigned char *p = (const unsigned char *)text; *p; p++) {
        int glyph = *p >= 32 && *p <= 126 ? *p - 32 : '?' - 32;
        stbtt_aligned_quad q;
        stbtt_GetBakedQuad(glyphs, ATLAS_WIDTH, ATLAS_HEIGHT, glyph, &pen_x, &baseline, &q, 1);
        int left = (int)q.x0, top = (int)q.y0;
        int atlas_x = glyphs[glyph].x0, atlas_y = glyphs[glyph].y0;
        int w = glyphs[glyph].x1 - atlas_x, h = glyphs[glyph].y1 - atlas_y;
        for (int row = 0; row < h; row++) {
            for (int col = 0; col < w; col++) {
                unsigned char alpha = atlas[(atlas_y + row) * ATLAS_WIDTH + atlas_x + col];
                if (alpha)
                    blend_pixel(pixels, BANNER_WIDTH, BANNER_HEIGHT, BANNER_WIDTH, left + col,
                                top + row, color & 255, (color >> 8) & 255,
                                (color >> 16) & 255, alpha);
            }
        }
    }
}

static void render_banner(uint32_t *pixels)
{
    const uint32_t text = rgb_pixel(225, 232, 240);
    const uint32_t muted = rgb_pixel(155, 164, 174);
    const uint32_t colors[] = { rgb_pixel(88, 166, 255), rgb_pixel(240, 136, 62),
                                rgb_pixel(188, 140, 255), rgb_pixel(63, 185, 80),
                                rgb_pixel(139, 148, 158) };
    char line[64], cpu[16], mem[16], vertices[16];

    fill_solid(pixels, BANNER_WIDTH, BANNER_HEIGHT, BANNER_WIDTH, 0, 0,
               BANNER_WIDTH, BANNER_HEIGHT, rgb_pixel(14, 17, 23));
    fill_solid(pixels, BANNER_WIDTH, BANNER_HEIGHT, BANNER_WIDTH, 0, 0,
               BANNER_WIDTH, 2, rgb_pixel(48, 54, 61));
    if (!g_has_sample) {
        banner_text(pixels, 12, 12, "STATS: SAMPLING...", colors[0]);
        return;
    }
    if (g_sample.cpu_mhz)
        snprintf(cpu, sizeof(cpu), "%uMHz", g_sample.cpu_mhz);
    else
        snprintf(cpu, sizeof(cpu), "--");
    if (g_sample.memory_mhz)
        snprintf(mem, sizeof(mem), "%uMHz", g_sample.memory_mhz);
    else
        snprintf(mem, sizeof(mem), "--");
    format_count(vertices, sizeof(vertices), g_sample.vertices);
    snprintf(line, sizeof(line), "FPS %.1f  CPU %.0f%%", g_sample.fps, g_sample.cpu_pct);
    banner_text(pixels, 12, 8, line, colors[0]);
    snprintf(line, sizeof(line), "CPU %s MEM %s", cpu, mem);
    banner_text(pixels, 12, 29, line, text);
    if (g_sample.available_mb)
        snprintf(line, sizeof(line), "AVAIL %uM RSS %uM", g_sample.available_mb, g_sample.rss_mb);
    else
        snprintf(line, sizeof(line), "AVAIL -- RSS %uM", g_sample.rss_mb);
    banner_text(pixels, 12, 50, line, text);
    snprintf(line, sizeof(line), "SCN %u DRAW %u/%u", g_sample.scenes,
             g_sample.gl_draws, g_sample.vita_draws);
    banner_text(pixels, 12, 71, line, muted);
    snprintf(line, sizeof(line), "TEX %u/%uM %u/%u %.0f%%", g_sample.tex_used_mb,
             g_sample.tex_budget_mb, g_sample.tex_slots_used, g_sample.tex_slots_total,
             g_sample.tex_hit_pct);
    banner_text(pixels, 12, 92, line, muted);

    snprintf(line, sizeof(line), "FRAME %.1fMS", g_sample.total_ms);
    banner_text(pixels, 332, 8, line, text);
    {
        const double parts[] = { g_sample.guest_ms, g_sample.draw_ms, g_sample.end_ms,
                                 g_sample.present_ms, g_sample.vblank_ms };
        double scale = g_sample.total_ms > 16.666667 ? g_sample.total_ms : 16.666667;
        double sum = 0.0;
        int previous = 332;
        fill_solid(pixels, BANNER_WIDTH, BANNER_HEIGHT, BANNER_WIDTH, 332, 28, 296, 7,
                   rgb_pixel(40, 45, 52));
        for (int i = 0; i < 5; i++) {
            sum += parts[i];
            int next = 332 + (int)(sum / scale * 296.0 + 0.5);
            if (next > 628) next = 628;
            if (next > previous)
                fill_solid(pixels, BANNER_WIDTH, BANNER_HEIGHT, BANNER_WIDTH,
                           previous, 28, next - previous, 7, colors[i]);
            previous = next > previous ? next : previous;
        }
    }
    snprintf(line, sizeof(line), "GUEST %.1f", g_sample.guest_ms);
    banner_text(pixels, 332, 41, line, colors[0]);
    snprintf(line, sizeof(line), "DRAW %.1f", g_sample.draw_ms);
    banner_text(pixels, 476, 41, line, colors[1]);
    snprintf(line, sizeof(line), "END %.1f", g_sample.end_ms);
    banner_text(pixels, 332, 62, line, colors[2]);
    snprintf(line, sizeof(line), "PRES %.1f", g_sample.present_ms);
    banner_text(pixels, 476, 62, line, colors[3]);
    snprintf(line, sizeof(line), "VBLK %.1f", g_sample.vblank_ms);
    banner_text(pixels, 332, 80, line, colors[4]);
    snprintf(line, sizeof(line), "VTX %s", vertices);
    banner_text(pixels, 476, 80, line, text);
    snprintf(line, sizeof(line), "%dx%d %s S%u I%u", g_sample.width, g_sample.height,
             g_sample.direct_present ? "GL" : "FB", g_sample.skipped, g_sample.idle);
    banner_text(pixels, 332, 98, line, muted);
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

static void draw_timing_entry(uint32_t *pixels, int width, int height, int pitch, int x, int y,
                              uint32_t swatch, const char *label, double ms, uint32_t text_color)
{
    char line[24];

    fill_solid(pixels, width, height, pitch, x, y + 1, 5, 5, swatch);
    snprintf(line, sizeof(line), "%-5s %4.1fms", label, ms);
    draw_text(pixels, width, height, pitch, x + 7, y, line, text_color);
}

void fps_overlay_render(uint32_t *pixels, int width, int height, int pitch)
{
    int panel_x, panel_y;
    int x0, y0;
    char line[48];
    char vtx_buf[16];
    const uint32_t c_title = rgb_pixel(88, 166, 255);
    const uint32_t c_text = rgb_pixel(225, 232, 240);
    const uint32_t c_muted = rgb_pixel(155, 164, 174);
    const uint32_t c_guest = rgb_pixel(88, 166, 255);
    const uint32_t c_draw = rgb_pixel(240, 136, 62);
    const uint32_t c_end = rgb_pixel(188, 140, 255);
    const uint32_t c_present = rgb_pixel(63, 185, 80);
    const uint32_t c_vblank = rgb_pixel(139, 148, 158);

    if (!fps_overlay_enabled() || !pixels || width <= 0 || height <= 0 || pitch < width)
        return;

    panel_x = width - PANEL_WIDTH - PANEL_MARGIN;
    panel_y = PANEL_MARGIN;
    if (panel_x < 0)
        panel_x = 0;
    if (panel_y + PANEL_HEIGHT > height)
        panel_y = height > PANEL_HEIGHT ? height - PANEL_HEIGHT : 0;

    fill_rect(pixels, width, height, pitch, panel_x, panel_y, PANEL_WIDTH, PANEL_HEIGHT, 48, 54, 61,
              210);
    fill_rect(pixels, width, height, pitch, panel_x + 1, panel_y + 1, PANEL_WIDTH - 2,
              PANEL_HEIGHT - 2, 14, 17, 23, 210);

    x0 = panel_x + PANEL_PAD_X;
    y0 = panel_y + 6;

    if (!g_has_sample) {
        draw_text(pixels, width, height, pitch, x0, y0, "STATS", c_title);
        draw_text(pixels, width, height, pitch, x0, y0 + 14, "Sampling (1s)...", c_muted);
        return;
    }

    /* Line 1: FPS, CPU %, RSS. */
    snprintf(line, sizeof(line), "FPS %5.1f", g_sample.fps);
    draw_text(pixels, width, height, pitch, x0, y0, line, c_title);
    snprintf(line, sizeof(line), "CPU %3.0f%%  RSS %uM", g_sample.cpu_pct, g_sample.rss_mb);
    draw_text(pixels, width, height, pitch, x0 + 11 * CHAR_ADV, y0, line, c_text);

    /* Line 2: Resolution, present path, skip/idle counts. */
    snprintf(line, sizeof(line), "%dx%d %-2s  Skp %-3u Idl %u", g_sample.width, g_sample.height,
             g_sample.direct_present ? "GL" : "FB", g_sample.skipped, g_sample.idle);
    draw_text(pixels, width, height, pitch, x0, y0 + 10, line, c_text);

    /* Line 3: Sampled frame GXM workload. */
    format_count(vtx_buf, sizeof(vtx_buf), g_sample.vertices);
    snprintf(line, sizeof(line), "Scn %-2u Drw %u/%u  Vtx %s", g_sample.scenes,
             g_sample.gl_draws, g_sample.vita_draws, vtx_buf);
    draw_text(pixels, width, height, pitch, x0, y0 + 20, line, c_text);

    /* Line 4: Texture cache usage and hit rate. */
    snprintf(line, sizeof(line), "Tex %u/%uM (%u/%u) Hit %.0f%%", g_sample.tex_used_mb,
             g_sample.tex_budget_mb, g_sample.tex_slots_used, g_sample.tex_slots_total,
             g_sample.tex_hit_pct);
    draw_text(pixels, width, height, pitch, x0, y0 + 30, line, c_muted);

    /* Divider. */
    fill_solid(pixels, width, height, pitch, x0, y0 + 41, BAR_WIDTH, 1, rgb_pixel(48, 54, 61));

    /* Sampled frame timing header. */
    snprintf(line, sizeof(line), "Sampled frame: %.1fms (%.0f%% 60Hz)", g_sample.total_ms,
             g_sample.total_ms * 100.0 / 16.666667);
    draw_text(pixels, width, height, pitch, x0, y0 + 45, line, c_text);

    /* Stacked timing bar. */
    {
        int bar_y = y0 + 55;
        double scale_ms = g_sample.total_ms > 16.666667 ? g_sample.total_ms : 16.666667;
        const struct {
            double ms;
            uint32_t color;
        } segs[5] = {
            {g_sample.guest_ms, c_guest},
            {g_sample.draw_ms, c_draw},
            {g_sample.end_ms, c_end},
            {g_sample.present_ms, c_present},
            {g_sample.vblank_ms, c_vblank},
        };
        double acc_ms = 0.0;
        int prev_x = x0;

        fill_solid(pixels, width, height, pitch, x0, bar_y, BAR_WIDTH, BAR_HEIGHT,
                   rgb_pixel(26, 31, 38));

        for (int i = 0; i < 5; i++) {
            int next_x;

            acc_ms += segs[i].ms;
            next_x = x0 + (int)(acc_ms / scale_ms * BAR_WIDTH + 0.5);
            if (next_x > x0 + BAR_WIDTH)
                next_x = x0 + BAR_WIDTH;
            if (next_x > prev_x) {
                fill_solid(pixels, width, height, pitch, prev_x, bar_y, next_x - prev_x,
                           BAR_HEIGHT, segs[i].color);
                prev_x = next_x;
            }
        }

        if (g_sample.total_ms > 16.666667) {
            int budget_x = x0 + (int)(16.666667 / scale_ms * BAR_WIDTH + 0.5);

            if (budget_x > x0 && budget_x < x0 + BAR_WIDTH)
                fill_solid(pixels, width, height, pitch, budget_x, bar_y - 1, 1, BAR_HEIGHT + 2,
                           rgb_pixel(255, 255, 255));
        }
    }

    /* Breakdown legend & timings (two compact columns). */
    draw_timing_entry(pixels, width, height, pitch, x0, y0 + 66, c_guest, "Guest",
                      g_sample.guest_ms, c_text);
    draw_timing_entry(pixels, width, height, pitch, x0 + 112, y0 + 66, c_draw, "Draw",
                      g_sample.draw_ms, c_text);

    draw_timing_entry(pixels, width, height, pitch, x0, y0 + 76, c_end, "End", g_sample.end_ms,
                      c_text);
    draw_timing_entry(pixels, width, height, pitch, x0 + 112, y0 + 76, c_present, "Pres",
                      g_sample.present_ms, c_text);

    draw_timing_entry(pixels, width, height, pitch, x0, y0 + 86, c_vblank, "Vblk",
                      g_sample.vblank_ms, c_text);
    snprintf(line, sizeof(line), "Total %4.1fms", g_sample.total_ms);
    draw_text(pixels, width, height, pitch, x0 + 112 + 7, y0 + 86, line, c_muted);
}

const uint32_t *fps_overlay_image(int *width, int *height)
{
    static uint32_t image[BANNER_WIDTH * BANNER_HEIGHT];

    if (!fps_overlay_enabled())
        return NULL;

    if (g_image_dirty) {
        /* The pane is opaque after compositing onto a black canvas; render into a
           standalone image so GPU presentation can draw it over the game. */
        memset(image, 0, sizeof(image));
        render_banner(image);
        g_image_dirty = false;
    }

    if (width)
        *width = BANNER_WIDTH;
    if (height)
        *height = BANNER_HEIGHT;
    return image;
}
