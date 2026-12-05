#pragma once

#include <string>

#include <lvgl.h>

#include "theme.h"

namespace launcher::next::ui
{
/* Thin wrappers around the LVGL object tree. They keep the screen code free of
   repetitive style setup and only touch a property when it actually changes. */
lv_obj_t *box(lv_obj_t *parent, float x, float y, float w, float h, uint32_t bg,
              lv_opa_t bg_opa = 255, float radius = 0.0f, float border_w = 0.0f,
              uint32_t border = color_border);

lv_obj_t *label(lv_obj_t *parent, float x, float y, const char *text, const lv_font_t *font,
                uint32_t color, float max_w = 0.0f,
                lv_label_long_mode_t long_mode = LV_LABEL_LONG_MODE_DOTS);
lv_obj_t *wrap_label(lv_obj_t *parent, float x, float y, float w, float h, const char *text,
                     const lv_font_t *font, uint32_t color);
lv_obj_t *centered_label(lv_obj_t *parent, const char *text, const lv_font_t *font,
                         uint32_t color);

void set_text(lv_obj_t *obj, const std::string &text);
void set_text(lv_obj_t *obj, const char *text);
void set_visible(lv_obj_t *obj, bool visible);
void set_opa_if_changed(lv_obj_t *obj, lv_opa_t opa);
void set_pos_if_changed(lv_obj_t *obj, int32_t x, int32_t y);
void set_size_if_changed(lv_obj_t *obj, int32_t w, int32_t h);
void set_bg(lv_obj_t *obj, uint32_t color, lv_opa_t opa);
void set_border(lv_obj_t *obj, uint32_t color, lv_opa_t opa, int32_t width);
void set_gradient_vertical(lv_obj_t *obj, uint32_t top, lv_opa_t top_opa, uint32_t bottom,
                           lv_opa_t bottom_opa);
void set_focus_ring(lv_obj_t *obj, bool focused);
void style_card(lv_obj_t *obj, bool focused, float radius = 6.0f);
void set_letter_space(lv_obj_t *obj, int32_t space);

void flex_row(lv_obj_t *obj, int32_t gap, lv_flex_align_t main_align = LV_FLEX_ALIGN_START);
void flex_column(lv_obj_t *obj, int32_t gap, lv_flex_align_t main_align = LV_FLEX_ALIGN_START);

struct Keycap {
    lv_obj_t *root = nullptr;
    lv_obj_t *label = nullptr;
};
Keycap make_keycap(lv_obj_t *parent, const char *key_text);
void move_keycap(Keycap &keycap, lv_obj_t *new_parent);

std::string upper_ascii(const std::string &text);
} // namespace launcher::next::ui
