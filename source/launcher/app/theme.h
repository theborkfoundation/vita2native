#pragma once

#include <cstdint>

#include <lvgl.h>

namespace launcher::next::ui
{
/*
 * 3.5" 640x480 is about 229 PPI (0.111 mm per pixel). The layout is tuned for
 * that panel: 24 px page margins, 16 px body text, 60-86 px rows and 20x18 px
 * keyboard caps rather than desktop-sized controls.
 */
inline constexpr int screen_width = 640;
inline constexpr int screen_height = 480;
inline constexpr int bar_height = 56;
inline constexpr int content_height = screen_height - bar_height;

/* Vercel-style dark palette: black canvas, neutral grays, one white accent. */
inline constexpr uint32_t color_bg = 0x000000;
inline constexpr uint32_t color_surface = 0x050505;
inline constexpr uint32_t color_surface_2 = 0x0a0a0a;
inline constexpr uint32_t color_surface_3 = 0x111111;
inline constexpr uint32_t color_border = 0x1f1f1f;
inline constexpr uint32_t color_border_strong = 0x3f3f46;
inline constexpr uint32_t color_text = 0xfafafa;
inline constexpr uint32_t color_text_dim = 0xa1a1aa;
inline constexpr uint32_t color_text_mute = 0x71717a;
inline constexpr uint32_t color_accent = 0xffffff;
inline constexpr uint32_t color_danger = 0xf87171;
inline constexpr uint32_t color_danger_bg = 0xe5484d;
inline constexpr uint32_t color_success = 0x50e3c2;

struct Fonts {
    lv_font_t *body_11 = nullptr;
    lv_font_t *body_13 = nullptr;
    lv_font_t *body_14 = nullptr;
    lv_font_t *body_15 = nullptr;
    lv_font_t *body_16 = nullptr;

    lv_font_t *medium_11 = nullptr;
    lv_font_t *medium_12 = nullptr;
    lv_font_t *medium_14 = nullptr;
    lv_font_t *medium_16 = nullptr;

    lv_font_t *semibold_15 = nullptr;
    lv_font_t *semibold_17 = nullptr;
    lv_font_t *semibold_20 = nullptr;
    lv_font_t *semibold_22 = nullptr;
    lv_font_t *semibold_24 = nullptr;
    lv_font_t *semibold_28 = nullptr;

    lv_font_t *mono_8 = nullptr;
    lv_font_t *mono_9 = nullptr;
    lv_font_t *mono_10 = nullptr;
    lv_font_t *mono_11 = nullptr;
    lv_font_t *mono_12 = nullptr;

    lv_font_t *icon_12 = nullptr;
    lv_font_t *icon_14 = nullptr;
    lv_font_t *icon_16 = nullptr;
    lv_font_t *icon_18 = nullptr;
};

extern float ui_scale;
extern Fonts fonts;

int32_t S(float value);
int32_t S_border(float value);
lv_color_t C(uint32_t hex);
bool init_fonts();
void destroy_fonts();
} // namespace launcher::next::ui
