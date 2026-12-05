#include "ui_common.h"

#include "../icons.h"
#include "images.h"

#include <algorithm>
#include <cctype>
#include <cmath>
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

std::string game_name(const Model &model)
{
    if (model.menu_game >= 0 && model.menu_game < static_cast<int>(model.games.size()))
        return model.games[model.menu_game].name;
    return "this game";
}

void sync_confirm(const Model &model, float progress)
{
    ConfirmWidgets &c = ui().confirm;
    set_visible(c.backdrop, true);

    const bool quit = model.modal == Modal::Quit;
    if (ui().last_confirm_kind != model.modal ||
        ui().last_confirm_focus != model.confirm_focus ||
        ui().last_confirm_game != model.menu_game) {
        if (quit) {
            set_text(c.title, "Quit Vita2Native?");
            set_text(c.body, "The launcher will close and return to the system.");
            set_text(c.confirm_label, "QUIT");
            set_bg(c.confirm, color_accent, 255);
            lv_obj_set_style_text_color(c.confirm_label, C(color_bg), 0);
        } else {
            set_text(c.title, "Delete this game?");
            set_text(c.body, "Remove " + game_name(model) +
                                 " and its saved data. This cannot be undone.");
            set_text(c.confirm_label, "DELETE");
            set_bg(c.confirm, color_danger_bg, 255);
            lv_obj_set_style_text_color(c.confirm_label, C(color_text), 0);
        }
        ui().last_confirm_kind = model.modal;
        ui().last_confirm_focus = model.confirm_focus;
        ui().last_confirm_game = model.menu_game;
    }

    set_size_if_changed(c.card, S(360), S(quit ? 164 : 184));
    set_size_if_changed(c.body, S(312), S(quit ? 24 : 46));
    const float button_y = quit ? 108.0f : 128.0f;
    set_pos_if_changed(c.cancel, S(136), S(button_y));
    set_pos_if_changed(c.confirm, S(240), S(button_y));

    const bool cancel_focus = model.confirm_focus == 0;
    set_focus_ring(c.cancel, cancel_focus);
    set_focus_ring(c.confirm, !cancel_focus);

    const lv_opa_t backdrop_opa = static_cast<lv_opa_t>(std::lround(200.0f * progress));
    lv_obj_set_style_bg_opa(c.backdrop, backdrop_opa, 0);
    set_opa_if_changed(c.card, static_cast<lv_opa_t>(std::lround(255.0f * progress)));
    set_pos_if_changed(c.card, S(140), S(148 + 8.0f * (1.0f - progress)));
}

void sync_menu(const Model &model, float progress)
{
    GameMenuWidgets &m = ui().menu;
    set_visible(m.backdrop, true);

    if (model.menu_game >= 0 && model.menu_game < static_cast<int>(model.games.size())) {
        const Game &game = model.games[model.menu_game];
        set_text(m.name, game.name);
        set_text(m.title_id, game.title_id);
        const lv_image_dsc_t *art = game_art(game, S(36), S(36));
        if (m.art != art) {
            m.art = art;
            if (art) {
                lv_image_set_src(m.icon, art);
                set_visible(m.icon, true);
                set_visible(m.fallback, false);
            } else {
                set_visible(m.icon, false);
                set_text(m.fallback, initials(game.name));
                set_visible(m.fallback, true);
            }
        }
    }

    for (int i = 0; i < 2; ++i) {
        MenuItemWidgets &item = m.items[static_cast<size_t>(i)];
        const bool focused = i == model.menu_focus;
        set_bg(item.root, focused ? color_surface_3 : color_surface_2, 255);
        set_border(item.root, focused ? color_border_strong : color_surface_2, 255,
                   S_border(1));
        lv_obj_set_style_text_color(item.chevron,
                                    C(focused ? color_text : color_text_mute), 0);
    }


    const lv_opa_t backdrop_opa = static_cast<lv_opa_t>(std::lround(200.0f * progress));
    lv_obj_set_style_bg_opa(m.backdrop, backdrop_opa, 0);
    set_opa_if_changed(m.card, static_cast<lv_opa_t>(std::lround(255.0f * progress)));
    set_pos_if_changed(m.card, S(120), S(104 + 8.0f * (1.0f - progress)));
}

void sync_about(float progress)
{
    AboutWidgets &a = ui().about;
    set_visible(a.backdrop, true);
    const lv_opa_t backdrop_opa = static_cast<lv_opa_t>(std::lround(200.0f * progress));
    lv_obj_set_style_bg_opa(a.backdrop, backdrop_opa, 0);
    set_opa_if_changed(a.card, static_cast<lv_opa_t>(std::lround(255.0f * progress)));
    set_pos_if_changed(a.card, S(110), S(116 + 8.0f * (1.0f - progress)));
}

void sync_download_modal(const Model &model, float progress)
{
    DownloadModalWidgets &d = ui().download_modal;
    set_visible(d.backdrop, true);

    if (model.download_game < 0 || model.download_game >= static_cast<int>(model.catalog.size()))
        return;
    const CatalogItem &item = model.catalog[model.download_game];
    const bool failed = model.download_failed;
    const bool cancelled = model.download_cancelled;
    const bool finished = model.download_done || failed || cancelled;
    const float done = model.download_done
                           ? 1.0f
                           : ((failed || cancelled)
                                  ? 0.0f
                                  : std::clamp(model.download_progress, 0.0f, 1.0f));

    set_text(d.eyebrow, failed ? "DOWNLOAD FAILED"
                              : (cancelled ? "CANCELLED"
                                           : (model.download_done ? "INSTALLED"
                                                                  : "DOWNLOADING")));
    set_text(d.title, item.name);
    set_text(d.meta, item.title_id + " · " + item.region + " · " + item.size);
    set_text(d.status,
             failed ? (model.download_error.empty() ? "The download failed." : model.download_error)
                    : (cancelled
                           ? "Download cancelled."
                           : (model.download_done
                                  ? "Ready to play."
                                  : (model.download_status.empty() ? "Downloading..."
                                                                   : model.download_status))));
    set_text(d.hint,
             finished ? "A CLOSE" : (model.download_cancelling ? "PLEASE WAIT" : "B CANCEL"));

    char percent[8];
    std::snprintf(percent, sizeof(percent), "%d%%",
                  static_cast<int>(std::lround(done * 100.0f)));
    set_text(d.percent, percent);

    const int32_t fill = S(372.0f * done);
    if (lv_obj_get_width(d.bar_fill) != fill)
        lv_obj_set_width(d.bar_fill, fill);

    const lv_opa_t backdrop_opa = static_cast<lv_opa_t>(std::lround(200.0f * progress));
    lv_obj_set_style_bg_opa(d.backdrop, backdrop_opa, 0);
    set_opa_if_changed(d.card, static_cast<lv_opa_t>(std::lround(255.0f * progress)));
    set_pos_if_changed(d.card, S(110), S(130 + 8.0f * (1.0f - progress)));
}

void sync_settings_modal(const Model &model, float progress)
{
    SettingsModalWidgets &s = ui().settings_modal;
    set_visible(s.backdrop, true);

    if (model.settings_game < 0 ||
        model.settings_game >= static_cast<int>(model.games.size()))
        return;
    const Game &game = model.games[model.settings_game];
    set_text(s.title, game.name);

    for (int i = 0; i < GameSettings::count; ++i) {
        SettingRowWidgets &row = s.rows[static_cast<size_t>(i)];
        const bool focused = i == model.settings_focus;
        style_card(row.root, focused, 5.0f);

        if (row.mode_pill) {
            const MsaaMode mode = game.settings.msaa;
            static constexpr const char *kModeText[] = { "Auto", "On", "Off" };
            set_text(row.mode_label, kModeText[static_cast<int>(mode)]);
            if (mode == MsaaMode::On) {
                set_bg(row.mode_pill, color_accent, 255);
                set_border(row.mode_pill, color_bg, 0, 0);
                lv_obj_set_style_text_color(row.mode_label, C(color_bg), 0);
            } else if (mode == MsaaMode::Off) {
                set_bg(row.mode_pill, color_surface, 255);
                set_border(row.mode_pill, color_border_strong, 255, S_border(1));
                lv_obj_set_style_text_color(row.mode_label, C(color_text_mute), 0);
            } else {
                set_bg(row.mode_pill, color_surface_3, 255);
                set_border(row.mode_pill, color_border_strong, 255, S_border(1));
                lv_obj_set_style_text_color(row.mode_label, C(color_text_dim), 0);
            }
        } else {
            const bool enabled = game.settings.value_at(i);
            set_bg(row.switch_track, enabled ? color_accent : 0x27272a, 255);
            set_bg(row.switch_thumb, enabled ? color_bg : color_text_mute, 255);
            set_pos_if_changed(row.switch_thumb, S(enabled ? 24.0f : 4.0f), S(4.0f));
        }
    }

    const lv_opa_t backdrop_opa = static_cast<lv_opa_t>(std::lround(200.0f * progress));
    lv_obj_set_style_bg_opa(s.backdrop, backdrop_opa, 0);
    set_opa_if_changed(s.card, static_cast<lv_opa_t>(std::lround(255.0f * progress)));
    set_pos_if_changed(s.card, S(80), S(70 + 8.0f * (1.0f - progress)));
}
} // namespace

void build_menu(GameMenuWidgets &m, lv_obj_t *parent)
{
    m.backdrop = box(parent, 0, 0, screen_width, screen_height, color_bg, 200);
    m.card = box(m.backdrop, 120, 104, 400, 220, color_surface_2, 255, 8, 1,
                 color_border_strong);

    m.icon_card = box(m.card, 20, 16, 36, 36, color_surface_3, 255, 4, 1, color_border);
    lv_obj_set_style_clip_corner(m.icon_card, true, 0);
    m.icon = lv_image_create(m.icon_card);
    lv_obj_remove_style_all(m.icon);
    lv_obj_set_size(m.icon, S(36), S(36));
    set_visible(m.icon, false);
    m.fallback = centered_label(m.icon_card, "", fonts.semibold_15, color_text_mute);

    m.name = label(m.card, 68, 14, "", fonts.semibold_17, color_text, 300);
    m.title_id = label(m.card, 68, 38, "", fonts.mono_9, color_text_mute, 300);
    set_letter_space(m.title_id, 1);

    box(m.card, 12, 66, 376, 1, color_border, 255);

    {
        MenuItemWidgets &item = m.items[0];
        item.root = box(m.card, 12, 78, 376, 54, color_surface_2, 255, 4, 1, color_surface_2);
        item.title = label(item.root, 12, 9, "Game settings", fonts.medium_14, color_text);
        item.sub = label(item.root, 12, 30, "Frame skip, render scale, MSAA and overlay",
                         fonts.body_11, color_text_dim, 320);
        item.chevron = label(item.root, 0, 0, icons::chevron_right, fonts.icon_14,
                             color_text_mute);
        lv_obj_align(item.chevron, LV_ALIGN_RIGHT_MID, -S(12), 0);
    }
    {
        MenuItemWidgets &item = m.items[1];
        item.root = box(m.card, 12, 138, 376, 54, color_surface_2, 255, 4, 1,
                        color_surface_2);
        item.title = label(item.root, 12, 9, "Delete game & data", fonts.medium_14,
                           color_danger);
        item.sub = label(item.root, 12, 30, "Removes the title and its saved data",
                         fonts.body_11, color_text_dim, 320);
        item.chevron = label(item.root, 0, 0, icons::chevron_right, fonts.icon_14,
                             color_text_mute);
        lv_obj_align(item.chevron, LV_ALIGN_RIGHT_MID, -S(12), 0);
    }

    m.hint = label(m.card, 12, 200, "A SELECT    B CLOSE", fonts.mono_8, color_text_mute);
    set_letter_space(m.hint, 1);

    lv_obj_add_flag(m.backdrop, LV_OBJ_FLAG_HIDDEN);
}

void build_about(AboutWidgets &a, lv_obj_t *parent)
{
    a.backdrop = box(parent, 0, 0, screen_width, screen_height, color_bg, 200);
    a.card = box(a.backdrop, 110, 116, 420, 248, color_surface_2, 255, 8, 1,
                 color_border_strong);

    a.eyebrow = label(a.card, 24, 18, "ABOUT", fonts.mono_9, color_text_mute);
    set_letter_space(a.eyebrow, 2);
    a.title = label(a.card, 24, 38, "Vita2Native", fonts.semibold_24, color_text);
    a.body = wrap_label(a.card, 24, 78, 372, 64,
                        "A PlayStation Vita compatibility layer for Linux. Vita titles run "
                        "natively on the host CPU - this is not an emulator.",
                        fonts.body_13, color_text_dim);

    a.divider = box(a.card, 24, 156, 372, 1, color_border, 255);

    a.project_label = label(a.card, 24, 172, "PROJECT", fonts.mono_8, color_text_mute);
    set_letter_space(a.project_label, 1);
    a.project_value = label(a.card, 0, 172, "vita2native", fonts.mono_9, color_text);
    lv_obj_align(a.project_value, LV_ALIGN_TOP_RIGHT, -S(24), S(172));

    a.version_label = label(a.card, 24, 188, "VERSION", fonts.mono_8, color_text_mute);
    set_letter_space(a.version_label, 1);
    a.version_value = label(a.card, 0, 188, "0.1 prototype", fonts.mono_9, color_text);
    lv_obj_align(a.version_value, LV_ALIGN_TOP_RIGHT, -S(24), S(188));

    a.hint = label(a.card, 0, 0, "B CLOSE", fonts.mono_9, color_text_mute);
    set_letter_space(a.hint, 1);
    lv_obj_align(a.hint, LV_ALIGN_BOTTOM_RIGHT, -S(24), -S(18));

    lv_obj_add_flag(a.backdrop, LV_OBJ_FLAG_HIDDEN);
}

void build_download_modal(DownloadModalWidgets &d, lv_obj_t *parent)
{
    d.backdrop = box(parent, 0, 0, screen_width, screen_height, color_bg, 200);
    d.card = box(d.backdrop, 110, 130, 420, 220, color_surface_2, 255, 8, 1,
                 color_border_strong);

    d.eyebrow = label(d.card, 24, 20, "DOWNLOADING", fonts.mono_9, color_text_mute);
    set_letter_space(d.eyebrow, 2);
    d.title = label(d.card, 24, 40, "", fonts.semibold_20, color_text, 372);
    d.meta = label(d.card, 24, 70, "", fonts.mono_10, color_text_dim, 372);

    d.status = label(d.card, 24, 98, "Downloading from the PlayStation CDN",
                     fonts.body_11, color_text_dim, 280);
    d.percent = label(d.card, 0, 98, "0%", fonts.mono_10, color_text);
    lv_obj_align(d.percent, LV_ALIGN_TOP_RIGHT, -S(24), S(98));

    d.bar_track = box(d.card, 24, 120, 372, 6, 0x27272a, 255, 3);
    d.bar_fill = box(d.bar_track, 0, 0, 0, 6, color_accent, 255, 3);

    d.hint = label(d.card, 0, 0, "PLEASE WAIT", fonts.mono_9, color_text_mute);
    set_letter_space(d.hint, 1);
    lv_obj_align(d.hint, LV_ALIGN_BOTTOM_RIGHT, -S(24), -S(18));

    lv_obj_add_flag(d.backdrop, LV_OBJ_FLAG_HIDDEN);
}

void build_settings_modal(SettingsModalWidgets &s, lv_obj_t *parent)
{
    s.backdrop = box(parent, 0, 0, screen_width, screen_height, color_bg, 200);
    s.card = box(s.backdrop, 80, 70, 480, 340, color_surface_2, 255, 8, 1,
                 color_border_strong);

    s.eyebrow = label(s.card, 24, 18, "GAME SETTINGS", fonts.mono_9, color_text_mute);
    set_letter_space(s.eyebrow, 2);
    s.title = label(s.card, 24, 38, "", fonts.semibold_20, color_text, 432);
    s.divider = box(s.card, 24, 70, 432, 1, color_border, 255);

    static constexpr const char *kTitles[GameSettings::count] = {
        "Auto frame skip",
        "Auto render scaling",
        "MSAA",
        "Stats overlay",
    };
    static constexpr const char *kSubtitles[GameSettings::count] = {
        "Skip frames when below 60 Hz",
        "Render at display resolution",
        "Follow the GPU, or force it on or off",
        "Show performance statistics",
    };

    for (int i = 0; i < GameSettings::count; ++i) {
        SettingRowWidgets &row = s.rows[static_cast<size_t>(i)];
        row.root = box(s.card, 16, 82.0f + i * 58.0f, 448, 50, color_surface, 255, 5, 1,
                       color_border);
        row.title = label(row.root, 14, 7, kTitles[i], fonts.medium_14, color_text, 310);
        row.subtitle = label(row.root, 14, 27, kSubtitles[i], fonts.body_11, color_text_dim, 310);
        if (i == 2) {
            row.mode_pill = box(row.root, 362, 12, 72, 26, color_surface_3, 255, 4, 1,
                                color_border_strong);
            row.mode_label = centered_label(row.mode_pill, "Auto", fonts.mono_9, color_text_dim);
        } else {
            row.switch_track = box(row.root, 390, 13, 44, 24, 0x27272a, 255, 4);
            row.switch_thumb = box(row.switch_track, 4, 4, 16, 16, color_text_mute, 255, 3);
        }
    }

    s.hint = label(s.card, 0, 0, "A TOGGLE    B CLOSE", fonts.mono_8, color_text_mute);
    set_letter_space(s.hint, 1);
    lv_obj_align(s.hint, LV_ALIGN_BOTTOM_RIGHT, -S(24), -S(16));

    lv_obj_add_flag(s.backdrop, LV_OBJ_FLAG_HIDDEN);
}

void sync_modals(const Model &model, uint32_t now)
{
    set_visible(ui().confirm.backdrop,
                model.modal == Modal::Quit || model.modal == Modal::DeleteGame);
    set_visible(ui().menu.backdrop, model.modal == Modal::GameMenu);
    set_visible(ui().about.backdrop, model.modal == Modal::About);
    set_visible(ui().download_modal.backdrop, model.modal == Modal::Downloading);
    set_visible(ui().settings_modal.backdrop, model.modal == Modal::Settings);

    if (model.modal == Modal::None)
        return;

    const float progress =
        std::clamp(static_cast<float>(now - model.modal_at) / 160.0f, 0.0f, 1.0f);

    if (model.modal == Modal::Quit || model.modal == Modal::DeleteGame)
        sync_confirm(model, progress);
    else if (model.modal == Modal::GameMenu)
        sync_menu(model, progress);
    else if (model.modal == Modal::About)
        sync_about(progress);
    else if (model.modal == Modal::Downloading)
        sync_download_modal(model, progress);
    else if (model.modal == Modal::Settings)
        sync_settings_modal(model, progress);
}

void sync_toast(const Model &model, uint32_t now)
{
    ToastWidgets &t = ui().toast;
    if (model.toast.empty() || model.modal != Modal::None) {
        set_visible(t.root, false);
        ui().last_toast.clear();
        return;
    }

    const uint32_t elapsed = now - model.toast_at;
    constexpr uint32_t duration = 2800;
    constexpr uint32_t fade = 180;
    float alpha = 1.0f;
    if (elapsed < fade)
        alpha = static_cast<float>(elapsed) / fade;
    else if (elapsed > duration - fade)
        alpha = static_cast<float>(duration - elapsed) / fade;
    alpha = std::clamp(alpha, 0.0f, 1.0f);
    if (alpha <= 0.0f) {
        set_visible(t.root, false);
        return;
    }

    if (ui().last_toast != model.toast) {
        set_text(t.label, model.toast);
        lv_point_t size{};
        lv_text_get_size(&size, model.toast.c_str(), fonts.medium_12, 0, 0, LV_COORD_MAX,
                         LV_TEXT_FLAG_NONE);
        const int32_t width = std::clamp(S(28) + size.x, S(140), S(520));
        lv_obj_set_width(t.root, width);
        lv_obj_set_width(t.label, width - S(28));
        ui().last_toast = model.toast;
    }

    set_visible(t.root, true);
    set_opa_if_changed(t.root, static_cast<lv_opa_t>(std::lround(alpha * 255.0f)));
    set_pos_if_changed(t.root, (S(static_cast<float>(screen_width)) - lv_obj_get_width(t.root)) / 2,
                       S(380.0f + 6.0f * (1.0f - alpha)));
}
} // namespace launcher::next::ui
