#include "widgets.h"

#include <algorithm>
#include <cctype>
#include <deque>

namespace launcher::next::ui
{
namespace
{
std::deque<lv_grad_dsc_t> gradients;

void clean_object(lv_obj_t *obj)
{
    lv_obj_remove_style_all(obj);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_CLICKABLE);
}
} // namespace

lv_obj_t *box(lv_obj_t *parent, float x, float y, float w, float h, uint32_t bg, lv_opa_t bg_opa,
              float radius, float border_w, uint32_t border)
{
    lv_obj_t *obj = lv_obj_create(parent);
    clean_object(obj);
    lv_obj_set_pos(obj, S(x), S(y));
    lv_obj_set_size(obj, S(w), S(h));
    lv_obj_set_style_bg_color(obj, C(bg), 0);
    lv_obj_set_style_bg_opa(obj, bg_opa, 0);
    lv_obj_set_style_radius(obj, S(radius), 0);
    lv_obj_set_style_border_color(obj, C(border), 0);
    lv_obj_set_style_border_opa(obj, border_w > 0.0f ? 255 : 0, 0);
    lv_obj_set_style_border_width(obj, S_border(border_w), 0);
    lv_obj_set_style_pad_all(obj, 0, 0);
    return obj;
}

lv_obj_t *label(lv_obj_t *parent, float x, float y, const char *text, const lv_font_t *font,
                uint32_t color, float max_w, lv_label_long_mode_t long_mode)
{
    lv_obj_t *obj = lv_label_create(parent);
    clean_object(obj);
    lv_obj_set_pos(obj, S(x), S(y));
    lv_obj_set_style_text_font(obj, font, 0);
    lv_obj_set_style_text_color(obj, C(color), 0);
    if (max_w > 0.0f) {
        lv_obj_set_width(obj, S(max_w));
        lv_label_set_long_mode(obj, long_mode);
    } else {
        lv_obj_set_width(obj, LV_SIZE_CONTENT);
    }
    lv_obj_set_height(obj, lv_font_get_line_height(font));
    lv_label_set_text(obj, text ? text : "");
    return obj;
}

lv_obj_t *wrap_label(lv_obj_t *parent, float x, float y, float w, float h, const char *text,
                     const lv_font_t *font, uint32_t color)
{
    lv_obj_t *obj = label(parent, x, y, text, font, color, w, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_height(obj, S(h));
    return obj;
}

lv_obj_t *centered_label(lv_obj_t *parent, const char *text, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *obj = label(parent, 0, 0, text, font, color);
    lv_obj_set_style_text_align(obj, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(obj);
    return obj;
}

void set_text(lv_obj_t *obj, const std::string &text)
{
    set_text(obj, text.c_str());
}

void set_text(lv_obj_t *obj, const char *text)
{
    if (!obj)
        return;
    const char *current = lv_label_get_text(obj);
    if (!text)
        text = "";
    if (!current || std::string(current) != text)
        lv_label_set_text(obj, text);
}

void set_visible(lv_obj_t *obj, bool visible)
{
    if (!obj)
        return;
    const bool hidden = lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN);
    if (visible && hidden)
        lv_obj_clear_flag(obj, LV_OBJ_FLAG_HIDDEN);
    else if (!visible && !hidden)
        lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
}

void set_opa_if_changed(lv_obj_t *obj, lv_opa_t opa)
{
    if (obj && lv_obj_get_style_opa(obj, LV_PART_MAIN) != opa)
        lv_obj_set_style_opa(obj, opa, 0);
}

void set_pos_if_changed(lv_obj_t *obj, int32_t x, int32_t y)
{
    if (obj && (lv_obj_get_style_x(obj, LV_PART_MAIN) != x ||
                lv_obj_get_style_y(obj, LV_PART_MAIN) != y))
        lv_obj_set_pos(obj, x, y);
}

void set_size_if_changed(lv_obj_t *obj, int32_t w, int32_t h)
{
    if (obj && (lv_obj_get_width(obj) != w || lv_obj_get_height(obj) != h))
        lv_obj_set_size(obj, w, h);
}

void set_bg(lv_obj_t *obj, uint32_t color, lv_opa_t opa)
{
    if (!obj)
        return;
    lv_obj_set_style_bg_color(obj, C(color), 0);
    lv_obj_set_style_bg_opa(obj, opa, 0);
}

void set_border(lv_obj_t *obj, uint32_t color, lv_opa_t opa, int32_t width)
{
    if (!obj)
        return;
    lv_obj_set_style_border_color(obj, C(color), 0);
    lv_obj_set_style_border_opa(obj, opa, 0);
    lv_obj_set_style_border_width(obj, width, 0);
}

void set_gradient_vertical(lv_obj_t *obj, uint32_t top, lv_opa_t top_opa, uint32_t bottom,
                           lv_opa_t bottom_opa)
{
    lv_grad_dsc_t &grad = gradients.emplace_back();
    grad = {};
    grad.dir = LV_GRAD_DIR_VER;
    grad.stops_count = 2;
    grad.stops[0].color = C(top);
    grad.stops[0].opa = top_opa;
    grad.stops[0].frac = 0;
    grad.stops[1].color = C(bottom);
    grad.stops[1].opa = bottom_opa;
    grad.stops[1].frac = 255;
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_grad(obj, &grad, 0);
}

void set_focus_ring(lv_obj_t *obj, bool focused)
{
    if (!obj)
        return;
    lv_obj_set_style_outline_color(obj, C(color_text), 0);
    lv_obj_set_style_outline_opa(obj, focused ? 255 : 0, 0);
    lv_obj_set_style_outline_width(obj, focused ? S_border(1) : 0, 0);
    lv_obj_set_style_outline_pad(obj, focused ? S(2) : 0, 0);
}

void style_card(lv_obj_t *obj, bool focused, float radius)
{
    if (!obj)
        return;
    set_bg(obj, focused ? color_surface_2 : color_surface, 255);
    set_border(obj, focused ? color_text : color_border, 255, S_border(1.0f));
    lv_obj_set_style_radius(obj, S(radius), 0);
}

void set_letter_space(lv_obj_t *obj, int32_t space)
{
    if (obj)
        lv_obj_set_style_text_letter_space(obj, S(static_cast<float>(space)), 0);
}

void flex_row(lv_obj_t *obj, int32_t gap, lv_flex_align_t main_align)
{
    lv_obj_set_flex_flow(obj, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(obj, main_align, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(obj, S(static_cast<float>(gap)), 0);
}

void flex_column(lv_obj_t *obj, int32_t gap, lv_flex_align_t main_align)
{
    lv_obj_set_flex_flow(obj, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(obj, main_align, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(obj, S(static_cast<float>(gap)), 0);
}

Keycap make_keycap(lv_obj_t *parent, const char *key_text)
{
    Keycap keycap;
    keycap.root = box(parent, 0, 0, 20, 18, color_surface_2, 255, 4, 1, color_border_strong);
    keycap.label = centered_label(keycap.root, key_text, fonts.mono_10, color_text_dim);
    return keycap;
}

std::string upper_ascii(const std::string &text)
{
    std::string result = text;
    std::transform(result.begin(), result.end(), result.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return result;
}
} // namespace launcher::next::ui
