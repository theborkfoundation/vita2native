#pragma once

#include <array>
#include <cstdint>
#include <string>

#include <lvgl.h>

#include "model.h"
#include "theme.h"
#include "widgets.h"

namespace launcher::next::ui
{
struct HomeRow {
    lv_obj_t *root = nullptr;
    lv_obj_t *icon_card = nullptr;
    lv_obj_t *icon = nullptr;
    lv_obj_t *fallback = nullptr;
    lv_obj_t *name = nullptr;
    lv_obj_t *meta = nullptr;
    lv_obj_t *action = nullptr;
    lv_obj_t *chevron = nullptr;
    const lv_image_dsc_t *art = nullptr;
};

struct HomeWidgets {
    lv_obj_t *layer = nullptr;
    lv_obj_t *eyebrow = nullptr;
    lv_obj_t *count = nullptr;
    std::array<HomeRow, home_visible_rows> rows;
    lv_obj_t *scroll_track = nullptr;
    lv_obj_t *scroll_thumb = nullptr;
    lv_obj_t *empty = nullptr;
    lv_obj_t *empty_title = nullptr;
};

struct DownloadRow {
    lv_obj_t *root = nullptr;
    lv_obj_t *name = nullptr;
    lv_obj_t *meta = nullptr;
    lv_obj_t *badge = nullptr;
    const lv_image_dsc_t *art = nullptr;
};

struct DownloadWidgets {
    lv_obj_t *layer = nullptr;
    lv_obj_t *search = nullptr;
    lv_obj_t *search_icon = nullptr;
    lv_obj_t *search_label = nullptr;
    lv_obj_t *region = nullptr;
    lv_obj_t *region_label = nullptr;
    lv_obj_t *sync = nullptr;
    lv_obj_t *sync_icon = nullptr;
    lv_obj_t *sync_label = nullptr;
    lv_obj_t *eyebrow = nullptr;
    lv_obj_t *results = nullptr;
    std::array<DownloadRow, download_visible_rows> rows;
    lv_obj_t *scroll_track = nullptr;
    lv_obj_t *scroll_thumb = nullptr;
    lv_obj_t *empty = nullptr;
    lv_obj_t *empty_title = nullptr;
    lv_obj_t *empty_body = nullptr;
};

struct OptionRow {
    lv_obj_t *root = nullptr;
    lv_obj_t *title = nullptr;
    lv_obj_t *desc = nullptr;
    lv_obj_t *chevron = nullptr;
    lv_obj_t *toggle_track = nullptr;
    lv_obj_t *toggle_thumb = nullptr;
};

struct OptionsWidgets {
    lv_obj_t *layer = nullptr;
    lv_obj_t *system_label = nullptr;
    lv_obj_t *info_label = nullptr;
    std::array<OptionRow, 2> rows;
};

struct FooterWidgets {
    lv_obj_t *layer = nullptr;
    lv_obj_t *line = nullptr;
    lv_obj_t *mark = nullptr;
    lv_obj_t *title = nullptr;
    lv_obj_t *guides = nullptr;
};

struct SplashWidgets {
    lv_obj_t *layer = nullptr;
    lv_obj_t *mark = nullptr;
    lv_obj_t *track = nullptr;
    lv_obj_t *fill = nullptr;
};

struct ConfirmWidgets {
    lv_obj_t *backdrop = nullptr;
    lv_obj_t *card = nullptr;
    lv_obj_t *title = nullptr;
    lv_obj_t *body = nullptr;
    lv_obj_t *cancel = nullptr;
    lv_obj_t *cancel_label = nullptr;
    lv_obj_t *confirm = nullptr;
    lv_obj_t *confirm_label = nullptr;
};

struct MenuItemWidgets {
    lv_obj_t *root = nullptr;
    lv_obj_t *title = nullptr;
    lv_obj_t *sub = nullptr;
    lv_obj_t *chevron = nullptr;
};

struct GameMenuWidgets {
    lv_obj_t *backdrop = nullptr;
    lv_obj_t *card = nullptr;
    lv_obj_t *icon_card = nullptr;
    lv_obj_t *icon = nullptr;
    lv_obj_t *fallback = nullptr;
    lv_obj_t *name = nullptr;
    lv_obj_t *title_id = nullptr;
    std::array<MenuItemWidgets, 2> items;
    lv_obj_t *hint = nullptr;
    const lv_image_dsc_t *art = nullptr;
};

struct AboutWidgets {
    lv_obj_t *backdrop = nullptr;
    lv_obj_t *card = nullptr;
    lv_obj_t *eyebrow = nullptr;
    lv_obj_t *title = nullptr;
    lv_obj_t *body = nullptr;
    lv_obj_t *divider = nullptr;
    lv_obj_t *project_label = nullptr;
    lv_obj_t *project_value = nullptr;
    lv_obj_t *version_label = nullptr;
    lv_obj_t *version_value = nullptr;
    lv_obj_t *hint = nullptr;
};

struct DownloadModalWidgets {
    lv_obj_t *backdrop = nullptr;
    lv_obj_t *card = nullptr;
    lv_obj_t *eyebrow = nullptr;
    lv_obj_t *title = nullptr;
    lv_obj_t *meta = nullptr;
    lv_obj_t *status = nullptr;
    lv_obj_t *percent = nullptr;
    lv_obj_t *bar_track = nullptr;
    lv_obj_t *bar_fill = nullptr;
    lv_obj_t *hint = nullptr;
};

struct OskKey {
    lv_obj_t *box = nullptr;
    lv_obj_t *label = nullptr;
};

struct SearchKeyboardWidgets {
    lv_obj_t *backdrop = nullptr;
    lv_obj_t *card = nullptr;
    lv_obj_t *eyebrow = nullptr;
    lv_obj_t *preview_box = nullptr;
    lv_obj_t *preview = nullptr;
    std::array<std::array<OskKey, 10>, 4> chars;
    std::array<OskKey, 4> actions;
};

struct SettingRowWidgets {
    lv_obj_t *root = nullptr;
    lv_obj_t *title = nullptr;
    lv_obj_t *subtitle = nullptr;
    lv_obj_t *switch_track = nullptr;
    lv_obj_t *switch_thumb = nullptr;
    lv_obj_t *mode_pill = nullptr;
    lv_obj_t *mode_label = nullptr;
};

struct SettingsModalWidgets {
    lv_obj_t *backdrop = nullptr;
    lv_obj_t *card = nullptr;
    lv_obj_t *eyebrow = nullptr;
    lv_obj_t *title = nullptr;
    lv_obj_t *divider = nullptr;
    std::array<SettingRowWidgets, GameSettings::count> rows;
    lv_obj_t *hint = nullptr;
};

struct ToastWidgets {
    lv_obj_t *root = nullptr;
    lv_obj_t *label = nullptr;
};

struct Ui {
    lv_obj_t *root = nullptr;
    lv_obj_t *top_band = nullptr;
    lv_obj_t *content = nullptr;

    HomeWidgets home;
    DownloadWidgets download;
    OptionsWidgets options;
    FooterWidgets footer;
    SplashWidgets splash;
    ConfirmWidgets confirm;
    GameMenuWidgets menu;
    AboutWidgets about;
    DownloadModalWidgets download_modal;
    SettingsModalWidgets settings_modal;
    SearchKeyboardWidgets keyboard;
    ToastWidgets toast;

    Screen last_screen = static_cast<Screen>(-1);
    Modal last_modal = static_cast<Modal>(-1);

    int last_confirm_focus = -1;
    int last_confirm_game = -1;
    Modal last_confirm_kind = Modal::None;

    std::string last_toast;
    std::string last_guide_key;

    int content_shift = 0;
};

Ui &ui();
void build_ui();
void build_home(HomeWidgets &widgets, lv_obj_t *parent);
void build_download(DownloadWidgets &widgets, lv_obj_t *parent);
void build_options(OptionsWidgets &widgets, lv_obj_t *parent);
void build_menu(GameMenuWidgets &widgets, lv_obj_t *parent);
void build_about(AboutWidgets &widgets, lv_obj_t *parent);
void build_download_modal(DownloadModalWidgets &widgets, lv_obj_t *parent);
void build_settings_modal(SettingsModalWidgets &widgets, lv_obj_t *parent);
void build_search_keyboard(SearchKeyboardWidgets &widgets, lv_obj_t *parent);
void sync_footer(const Model &model, uint32_t now);
void rebuild_guides(const Model &model);
void sync_home(const Model &model, uint32_t now);
void sync_download(const Model &model, uint32_t now);
void sync_options(const Model &model, uint32_t now);
void sync_modals(const Model &model, uint32_t now);
void sync_toast(const Model &model, uint32_t now);
void reset_screen_state();
} // namespace launcher::next::ui
