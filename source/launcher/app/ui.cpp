#include "ui.h"
#include "ui_common.h"

#include "../icons.h"
#include "images.h"

#include <SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace launcher::next::ui
{
namespace
{
lv_display_t *display = nullptr;
std::vector<uint8_t> framebuffer_data;
int fb_w = screen_width;
int fb_h = screen_height;
bool frame_flushed = false;
Ui g_ui;

float ease_out(float t)
{
    t = std::clamp(t, 0.0f, 1.0f);
    return 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t);
}

lv_opa_t opa_from_float(float alpha)
{
    return static_cast<lv_opa_t>(std::clamp(std::lround(alpha * 255.0f), 0L, 255L));
}

lv_obj_t *transparent_layer(lv_obj_t *parent, float x, float y, float w, float h)
{
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(obj, S(x), S(y));
    lv_obj_set_size(obj, S(w), S(h));
    return obj;
}

void build_footer(FooterWidgets &f, lv_obj_t *parent)
{
    f.layer = box(parent, 0, content_height, screen_width, bar_height, color_bg, 255);
    f.line = box(f.layer, 0, 0, screen_width, 1, color_border, 255);

    f.mark = lv_image_create(f.layer);
    lv_obj_remove_style_all(f.mark);
    lv_obj_remove_flag(f.mark, LV_OBJ_FLAG_SCROLLABLE);
    lv_image_set_src(f.mark, loader_mark(S(18)));
    lv_obj_set_pos(f.mark, S(24), S((bar_height - 18) / 2.0f));

    f.title = label(f.layer, 72, 21, "VITA2NATIVE", fonts.mono_12, color_text);
    set_letter_space(f.title, 2);

    f.guides = transparent_layer(f.layer, 160, 0, 456, bar_height);
    flex_row(f.guides, 14, LV_FLEX_ALIGN_END);
}

void build_splash(SplashWidgets &s, lv_obj_t *parent)
{
    s.layer = box(parent, 0, 0, screen_width, screen_height, color_bg, 255);

    s.mark = lv_image_create(s.layer);
    lv_obj_remove_style_all(s.mark);
    lv_obj_remove_flag(s.mark, LV_OBJ_FLAG_SCROLLABLE);
    lv_image_set_src(s.mark, loader_mark(S(36)));
    lv_obj_align(s.mark, LV_ALIGN_BOTTOM_MID, 0, -S(76));

    s.track = box(s.layer, 260, 430, 120, 4, 0x27272a, 255, 2);
    s.fill = box(s.track, 0, 0, 0, 4, color_accent, 255, 2);
}

void build_confirm(ConfirmWidgets &c, lv_obj_t *parent)
{
    c.backdrop = box(parent, 0, 0, screen_width, screen_height, color_bg, 200);
    c.card = box(c.backdrop, 130, 145, 380, 192, color_surface_2, 255, 8, 1, color_border_strong);

    c.title = label(c.card, 24, 24, "", fonts.semibold_20, color_text, 332);
    c.body = wrap_label(c.card, 24, 56, 332, 54, "", fonts.body_15, color_text_dim);

    c.cancel = box(c.card, 148, 132, 100, 38, color_surface_2, 255, 4, 1, color_border_strong);
    c.cancel_label = centered_label(c.cancel, "CANCEL", fonts.medium_14, color_text_dim);

    c.confirm = box(c.card, 256, 132, 100, 38, color_accent, 255, 4);
    c.confirm_label = centered_label(c.confirm, "QUIT", fonts.medium_14, color_bg);

    lv_obj_add_flag(c.backdrop, LV_OBJ_FLAG_HIDDEN);
}

void build_toast(ToastWidgets &t, lv_obj_t *parent)
{
    t.root = box(parent, 0, 374, 320, 36, color_surface_2, 255, 6, 1, color_border_strong);
    t.label = label(t.root, 16, 11, "", fonts.medium_14, color_text, 288);
    lv_obj_add_flag(t.root, LV_OBJ_FLAG_HIDDEN);
}

void rebuild_guides_for(const Model &model)
{
    lv_obj_clean(g_ui.footer.guides);

    auto add_guide = [&](std::initializer_list<const char *> keys, const char *action) {
        lv_obj_t *item = transparent_layer(g_ui.footer.guides, 0, 0, 10, 18);
        lv_obj_set_size(item, LV_SIZE_CONTENT, S(18));
        flex_row(item, 6);
        for (const char *key : keys)
            make_keycap(item, key);
        lv_obj_t *text = label(item, 0, 4, action, fonts.mono_10, color_text_mute);
        set_letter_space(text, 1);
    };

    if (model.search_keyboard_open) {
        add_guide({ "←", "→", "↑", "↓" }, "MOVE");
        add_guide({ "A" }, "TYPE");
        add_guide({ "B" }, "CLOSE");
        return;
    }
    if (model.modal == Modal::Downloading) {
        if (model.download_done || model.download_failed || model.download_cancelled)
            add_guide({ "A" }, "CLOSE");
        else if (model.download_cancelling)
            add_guide({}, "PLEASE WAIT");
        else
            add_guide({ "B" }, "CANCEL");
        return;
    }
    if (model.modal == Modal::Settings) {
        add_guide({ "A" }, "TOGGLE");
        add_guide({ "←", "→" }, "VALUE");
        add_guide({ "B" }, "CLOSE");
        return;
    }
    if (model.modal == Modal::Quit || model.modal == Modal::DeleteGame) {
        add_guide({ "A" }, "CONFIRM");
        add_guide({ "B" }, "CANCEL");
        return;
    }
    if (model.modal == Modal::GameMenu) {
        add_guide({ "A" }, "SELECT");
        add_guide({ "B" }, "CLOSE");
        return;
    }
    if (model.modal == Modal::About) {
        add_guide({ "B" }, "CLOSE");
        return;
    }

    switch (model.screen) {
    case Screen::Home:
        if (model.games.empty()) {
            add_guide({ "B" }, "EXIT");
        } else {
            add_guide({ "A" }, "PLAY");
            add_guide({ "X" }, "OPTIONS");
            add_guide({ "B" }, "EXIT");
            add_guide({ "L1", "R1" }, "SCROLL");
        }
        break;
    case Screen::Download:
        if (model.download_focus == DownloadFocus::List) {
            add_guide({ "A" }, "INSTALL");
            add_guide({ "X" }, "REFRESH");
        } else if (model.download_focus == DownloadFocus::Search) {
            add_guide({ "A" }, "KEYBOARD");
        } else if (model.download_focus == DownloadFocus::Region) {
            add_guide({ "A" }, "CHANGE");
        } else {
            add_guide({ "A" }, "SYNC");
        }
        add_guide({ "B" }, "BACK");
        if (model.download_focus == DownloadFocus::List)
            add_guide({ "L1", "R1" }, "SCROLL");
        break;
    case Screen::Options:
        add_guide({ "A" }, "TOGGLE");
        add_guide({ "B" }, "BACK");
        add_guide({ "L1", "R1" }, "SCROLL");
        break;
    }
    add_guide({ "←", "→" }, "SCREENS");
}

void sync_splash(const Model &model, uint32_t now)
{
    const float progress =
        std::clamp(static_cast<float>(now - model.started_at) / 2400.0f, 0.0f, 1.0f);
    const int32_t width = S(120.0f * progress);
    if (lv_obj_get_width(g_ui.splash.fill) != width)
        lv_obj_set_width(g_ui.splash.fill, width);
}

void hide_all_modals()
{
    set_visible(g_ui.confirm.backdrop, false);
    set_visible(g_ui.menu.backdrop, false);
    set_visible(g_ui.about.backdrop, false);
    set_visible(g_ui.download_modal.backdrop, false);
    set_visible(g_ui.settings_modal.backdrop, false);
    set_visible(g_ui.keyboard.backdrop, false);
}

void flush_cb(lv_display_t *disp, const lv_area_t *, uint8_t *)
{
    if (lv_display_flush_is_last(disp))
        frame_flushed = true;
    lv_display_flush_ready(disp);
}

void build_ui_tree()
{
    g_ui.root = lv_screen_active();
    lv_obj_remove_style_all(g_ui.root);
    lv_obj_clear_flag(g_ui.root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(g_ui.root, C(color_bg), 0);
    lv_obj_set_style_bg_opa(g_ui.root, LV_OPA_COVER, 0);

    g_ui.top_band = box(g_ui.root, 0, 0, screen_width, 190, color_bg, 255);
    set_gradient_vertical(g_ui.top_band, 0x101010, 255, color_bg, 0);

    g_ui.content = transparent_layer(g_ui.root, 0, 0, screen_width, content_height);
    build_home(g_ui.home, g_ui.content);
    build_download(g_ui.download, g_ui.content);
    build_options(g_ui.options, g_ui.content);

    build_footer(g_ui.footer, g_ui.root);
    build_splash(g_ui.splash, g_ui.root);

    build_confirm(g_ui.confirm, g_ui.root);
    build_menu(g_ui.menu, g_ui.root);
    build_about(g_ui.about, g_ui.root);
    build_download_modal(g_ui.download_modal, g_ui.root);
    build_settings_modal(g_ui.settings_modal, g_ui.root);
    build_search_keyboard(g_ui.keyboard, g_ui.root);
    build_toast(g_ui.toast, g_ui.root);

    set_visible(g_ui.home.layer, false);
    set_visible(g_ui.download.layer, false);
    set_visible(g_ui.options.layer, false);
    set_visible(g_ui.confirm.backdrop, false);
    set_visible(g_ui.menu.backdrop, false);
    set_visible(g_ui.about.backdrop, false);
    set_visible(g_ui.download_modal.backdrop, false);
    set_visible(g_ui.settings_modal.backdrop, false);
    set_visible(g_ui.keyboard.backdrop, false);
    set_visible(g_ui.toast.root, false);
}
} // namespace

Ui &ui()
{
    return g_ui;
}

bool initialize(float scale, std::string &error)
{
    ui_scale = std::max(1.0f, scale);
    fb_w = S(static_cast<float>(screen_width));
    fb_h = S(static_cast<float>(screen_height));

    lv_init();
    lv_tick_set_cb(SDL_GetTicks);

    framebuffer_data.assign(static_cast<size_t>(fb_w) * fb_h * 4, 0);
    display = lv_display_create(fb_w, fb_h);
    if (!display) {
        error = "Could not create the LVGL display.";
        shutdown();
        return false;
    }
    lv_display_set_color_format(display, LV_COLOR_FORMAT_XRGB8888);
    lv_display_set_buffers(display, framebuffer_data.data(), nullptr, framebuffer_data.size(),
                           LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(display, flush_cb);

    if (!init_fonts()) {
        error = "Could not load the Geist fonts.";
        shutdown();
        return false;
    }

    build_ui_tree();
    return true;
}

void shutdown()
{
    destroy_fonts();
    clear_image_cache();
    if (display) {
        lv_deinit();
        display = nullptr;
    }
    framebuffer_data.clear();
    g_ui = {};
}

void sync_footer(const Model &model, uint32_t)
{
    const char *title = "VITA2NATIVE";
    if (model.screen == Screen::Download)
        title = "DOWNLOAD";
    else if (model.screen == Screen::Options)
        title = "OPTIONS";
    set_text(g_ui.footer.title, title);

    std::string key = std::to_string(static_cast<int>(model.screen)) + ":" +
                      std::to_string(static_cast<int>(model.modal)) + ":" +
                      (model.games.empty() ? "0" : "1") + ":" +
                      std::to_string(static_cast<int>(model.download_focus)) + ":" +
                      (model.download_query.empty() ? "0" : "1") + ":" +
                      (model.search_keyboard_open ? "1" : "0") + ":" +
                      (model.modal == Modal::Downloading
                           ? ((model.download_done || model.download_failed ||
                               model.download_cancelled)
                                  ? "2"
                                  : (model.download_cancelling ? "1" : "0"))
                           : "0");
    if (key != g_ui.last_guide_key) {
        rebuild_guides_for(model);
        g_ui.last_guide_key = std::move(key);
    }
}

void sync(const Model &model)
{
    const uint32_t now = SDL_GetTicks();
    const bool splash = model.splash;

    set_visible(g_ui.splash.layer, splash);
    set_visible(g_ui.top_band, !splash);
    set_visible(g_ui.content, !splash);
    set_visible(g_ui.footer.layer, !splash);

    if (splash) {
        hide_all_modals();
        set_visible(g_ui.toast.root, false);
        sync_splash(model, now);
        g_ui.last_modal = Modal::None;
        return;
    }

    const bool screen_changed = model.screen != g_ui.last_screen;
    set_visible(g_ui.home.layer, model.screen == Screen::Home);
    set_visible(g_ui.download.layer, model.screen == Screen::Download);
    set_visible(g_ui.options.layer, model.screen == Screen::Options);

    const float enter =
        ease_out(std::clamp(static_cast<float>(now - model.entered_at) / 180.0f, 0.0f, 1.0f));
    set_opa_if_changed(g_ui.content, opa_from_float(enter));
    const int32_t shift = S(6.0f * (1.0f - enter));
    if (shift != g_ui.content_shift) {
        lv_obj_set_pos(g_ui.content, 0, shift);
        g_ui.content_shift = shift;
    }

    sync_footer(model, now);

    if (model.screen == Screen::Home)
        sync_home(model, now);
    else if (model.screen == Screen::Download)
        sync_download(model, now);
    else
        sync_options(model, now);

    sync_modals(model, now);
    sync_toast(model, now);

    g_ui.last_screen = model.screen;
    g_ui.last_modal = model.modal;
    (void)screen_changed;
}

bool render(bool force)
{
    frame_flushed = false;
    if (force && display) {
        lv_obj_invalidate(lv_screen_active());
        lv_refr_now(display);
    } else {
        lv_timer_handler();
    }
    return frame_flushed;
}

const uint8_t *framebuffer()
{
    return framebuffer_data.data();
}

int framebuffer_width()
{
    return fb_w;
}

int framebuffer_height()
{
    return fb_h;
}
} // namespace launcher::next::ui
