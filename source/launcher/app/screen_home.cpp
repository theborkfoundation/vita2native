#include "ui_common.h"

#include "../icons.h"
#include "images.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <string>

namespace launcher::next::ui
{
namespace
{
std::string initials(const std::string &name)
{
    std::string result;
    bool start = true;
    for (unsigned char c : name) {
        if (std::isalnum(c) && start) {
            result.push_back(static_cast<char>(std::toupper(c)));
            start = false;
            if (result.size() == 2)
                break;
        } else if (!std::isalnum(c)) {
            start = true;
        }
    }
    if (result.empty())
        result = "?";
    return result;
}

void update_row_art(HomeRow &row, const Game &game, int size)
{
    const lv_image_dsc_t *art = game_art(game, S(static_cast<float>(size)),
                                         S(static_cast<float>(size)));
    if (row.art == art)
        return;
    row.art = art;
    if (art) {
        lv_image_set_src(row.icon, art);
        set_visible(row.icon, true);
        set_visible(row.fallback, false);
    } else {
        set_visible(row.icon, false);
        set_text(row.fallback, initials(game.name));
        set_visible(row.fallback, true);
    }
}

void sync_row(const Model &model, int index)
{
    const int item = model.home_scroll + index;
    HomeRow &row = ui().home.rows[static_cast<size_t>(index)];
    const Game *game = model.game_at(index);
    if (!game) {
        set_visible(row.root, false);
        return;
    }
    set_visible(row.root, true);

    set_text(row.name, game->name);
    set_text(row.meta, game->meta);
    update_row_art(row, *game, 60);

    const bool focused = item == model.home_index;
    style_card(row.root, focused);
    set_text(row.action, focused ? "PLAY" : "");
    lv_obj_set_style_text_color(row.chevron,
                                C(focused ? color_text : color_text_mute), 0);
}
} // namespace

void build_home(HomeWidgets &h, lv_obj_t *parent)
{
    h.layer = box(parent, 0, 0, screen_width, content_height, color_bg, LV_OPA_TRANSP);

    h.eyebrow = label(h.layer, 24, 20, "ALL GAMES", fonts.mono_10, color_text_mute);
    set_letter_space(h.eyebrow, 2);
    h.count = label(h.layer, 0, 20, "00 GAMES", fonts.mono_10, color_text_mute);
    set_letter_space(h.count, 1);
    lv_obj_align(h.count, LV_ALIGN_TOP_RIGHT, -S(24), S(20));

    for (int i = 0; i < home_visible_rows; ++i) {
        HomeRow &row = h.rows[static_cast<size_t>(i)];
        row.root = box(h.layer, 24, 44.0f + i * 94.0f, 592, 86, color_surface, 255, 6, 1,
                       color_border);

        row.icon_card = box(row.root, 14, 13, 60, 60, color_surface_3, 255, 4, 1, color_border);
        lv_obj_set_style_clip_corner(row.icon_card, true, 0);

        row.icon = lv_image_create(row.icon_card);
        lv_obj_remove_style_all(row.icon);
        lv_obj_remove_flag(row.icon, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_size(row.icon, S(60), S(60));
        lv_obj_set_pos(row.icon, 0, 0);
        set_visible(row.icon, false);

        row.fallback = centered_label(row.icon_card, "", fonts.semibold_20, color_text_mute);

        row.name = label(row.root, 92, 13, "", fonts.semibold_20, color_text, 380);
        row.meta = label(row.root, 92, 43, "", fonts.mono_11, color_text_dim, 390);

        row.action = label(row.root, 0, 0, "", fonts.mono_10, color_text);
        set_letter_space(row.action, 1);
        lv_obj_align(row.action, LV_ALIGN_RIGHT_MID, -S(50), 0);

        row.chevron = label(row.root, 0, 0, icons::chevron_right, fonts.icon_16, color_text_mute);
        lv_obj_align(row.chevron, LV_ALIGN_RIGHT_MID, -S(20), 0);
    }

    h.empty = box(h.layer, 24, 44, 592, 368, color_surface, 255, 6, 1, color_border);
    h.empty_title = label(h.empty, 0, 0, "Your library is empty", fonts.semibold_24, color_text);
    lv_obj_align(h.empty_title, LV_ALIGN_CENTER, 0, 0);
    lv_obj_add_flag(h.empty, LV_OBJ_FLAG_HIDDEN);

    h.scroll_track = box(h.layer, 622, 44, 2, 368, color_border, 255, 1);
    h.scroll_thumb = box(h.layer, 622, 44, 2, 100, color_text_mute, 150, 1);
    lv_obj_add_flag(h.scroll_track, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(h.scroll_thumb, LV_OBJ_FLAG_HIDDEN);
}

void sync_home(const Model &model, uint32_t)
{
    char count[32];
    std::snprintf(count, sizeof(count), "%02d %s", static_cast<int>(model.games.size()),
                  model.games.size() == 1 ? "GAME" : "GAMES");
    set_text(ui().home.count, count);

    const bool empty = model.games.empty();
    set_visible(ui().home.empty, empty);
    for (int i = 0; i < home_visible_rows; ++i)
        sync_row(model, i);

    const int total = static_cast<int>(model.games.size());
    const bool scrollable = total > home_visible_rows;
    set_visible(ui().home.scroll_track, scrollable);
    set_visible(ui().home.scroll_thumb, scrollable);
    if (scrollable) {
        constexpr float track_h = 368.0f;
        const float thumb_h =
            std::max(40.0f, track_h * home_visible_rows / static_cast<float>(total));
        const float max_scroll = static_cast<float>(total - home_visible_rows);
        const float thumb_y =
            44.0f + (track_h - thumb_h) * (model.home_scroll / max_scroll);
        set_size_if_changed(ui().home.scroll_thumb, S(2.0f), S(thumb_h));
        set_pos_if_changed(ui().home.scroll_thumb, S(622.0f), S(thumb_y));
    }

}
} // namespace launcher::next::ui
