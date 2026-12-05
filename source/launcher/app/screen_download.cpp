#include "ui_common.h"

#include "../icons.h"

#include <algorithm>
#include <cstdio>
#include <string>

namespace launcher::next::ui
{
namespace
{
void sync_row(const Model &model, int row)
{
    DownloadWidgets &d = ui().download;
    const CatalogItem *item = model.catalog_at(row);
    DownloadRow &widget = d.rows[static_cast<size_t>(row)];
    if (!item) {
        set_visible(widget.root, false);
        return;
    }
    set_visible(widget.root, true);

    const int index = model.download_scroll + row;
    const bool selected = index == model.download_index;
    const bool focused = selected && model.download_focus == DownloadFocus::List;
    if (focused) {
        style_card(widget.root, true);
    } else if (selected) {
        set_bg(widget.root, color_surface_2, 255);
        set_border(widget.root, color_border, 255, S_border(1));
    } else {
        style_card(widget.root, false);
    }

    set_text(widget.name, item->name);
    set_text(widget.meta, item->title_id + " · " + item->region + " · " + item->size);

    if (item->state == CatalogItem::State::Installed) {
        set_text(widget.badge, "INSTALLED");
        lv_obj_set_style_text_color(widget.badge, C(color_text_mute), 0);
    } else if (item->state == CatalogItem::State::Installing) {
        char percent[8];
        std::snprintf(percent, sizeof(percent), "%d%%",
                      static_cast<int>(item->progress * 100.0f));
        set_text(widget.badge, percent);
        lv_obj_set_style_text_color(widget.badge, C(color_text_dim), 0);
    } else {
        set_text(widget.badge, "GET");
        lv_obj_set_style_text_color(
            widget.badge, C(focused ? color_text : selected ? color_text_dim : color_text_mute), 0);
    }
}
} // namespace

void build_download(DownloadWidgets &d, lv_obj_t *parent)
{
    d.layer = box(parent, 0, 0, screen_width, content_height, color_bg, LV_OPA_TRANSP);

    d.search = box(d.layer, 24, 18, 360, 40, color_surface, 255, 6, 1, color_border);
    d.search_icon = label(d.search, 14, 11, icons::search, fonts.icon_16, color_text_mute);
    d.search_label = label(d.search, 38, 11, "Search titles...", fonts.body_15, color_text_mute,
                           300);

    d.region = box(d.layer, 392, 18, 104, 40, color_surface, 255, 6, 1, color_border);
    d.region_label = centered_label(d.region, "ALL", fonts.mono_11, color_text);
    lv_obj_t *region_chevron =
        label(d.region, 0, 0, icons::chevron_down, fonts.icon_16, color_text_mute);
    lv_obj_align(region_chevron, LV_ALIGN_RIGHT_MID, -S(12), 0);

    d.sync = box(d.layer, 504, 18, 112, 40, color_surface, 255, 6, 1, color_border);
    lv_obj_t *sync_row = lv_obj_create(d.sync);
    lv_obj_remove_style_all(sync_row);
    lv_obj_remove_flag(sync_row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(sync_row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(sync_row, S(112), S(40));
    lv_obj_set_pos(sync_row, 0, 0);
    flex_row(sync_row, 6, LV_FLEX_ALIGN_CENTER);
    d.sync_icon = label(sync_row, 0, 0, icons::refresh_cw, fonts.icon_16, color_text_dim);
    d.sync_label = label(sync_row, 0, 0, "SYNC", fonts.mono_10, color_text_dim);
    set_letter_space(d.sync_label, 1);

    d.eyebrow = label(d.layer, 24, 70, "CATALOG", fonts.mono_10, color_text_mute);
    set_letter_space(d.eyebrow, 2);
    d.results = label(d.layer, 0, 70, "00 RESULTS", fonts.mono_10, color_text_mute);
    set_letter_space(d.results, 1);
    lv_obj_align(d.results, LV_ALIGN_TOP_RIGHT, -S(24), S(70));

    for (int i = 0; i < download_visible_rows; ++i) {
        DownloadRow &row = d.rows[static_cast<size_t>(i)];
        row.root = box(d.layer, 24, 92.0f + i * 65.0f, 592, 60, color_surface, 255, 5, 1,
                       color_border);
        row.name = label(row.root, 14, 9, "", fonts.medium_16, color_text, 480);
        row.meta = label(row.root, 14, 34, "", fonts.mono_11, color_text_dim, 480);
        row.badge = label(row.root, 0, 0, "GET", fonts.mono_10, color_text_mute);
        set_letter_space(row.badge, 1);
        lv_obj_align(row.badge, LV_ALIGN_RIGHT_MID, -S(16), 0);
    }

    d.scroll_track = box(d.layer, 622, 92, 2, 320, color_border, 255, 1);
    d.scroll_thumb = box(d.layer, 622, 92, 2, 100, color_text_mute, 150, 1);
    lv_obj_add_flag(d.scroll_track, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(d.scroll_thumb, LV_OBJ_FLAG_HIDDEN);

    d.empty = box(d.layer, 24, 92, 592, 320, color_surface, 255, 6, 1, color_border);
    d.empty_title = label(d.empty, 0, 0, "No titles found", fonts.semibold_20, color_text);
    lv_obj_align(d.empty_title, LV_ALIGN_CENTER, 0, -S(12));
    d.empty_body = label(d.empty, 0, 0, "Try another region filter.", fonts.body_14,
                         color_text_dim);
    lv_obj_align(d.empty_body, LV_ALIGN_CENTER, 0, S(16));
    lv_obj_add_flag(d.empty, LV_OBJ_FLAG_HIDDEN);
}

void sync_download(const Model &model, uint32_t)
{
    DownloadWidgets &d = ui().download;

    set_text(d.region_label, model.region());

    const bool search_focus = model.download_focus == DownloadFocus::Search;
    const bool region_focus = model.download_focus == DownloadFocus::Region;
    const bool sync_focus = model.download_focus == DownloadFocus::Sync;

    set_border(d.search, search_focus ? color_text : color_border, 255, S_border(1));
    set_border(d.region, region_focus ? color_text : color_border, 255, S_border(1));
    set_border(d.sync, sync_focus ? color_text : color_border, 255, S_border(1));

    if (model.download_query.empty()) {
        set_text(d.search_label, "Search titles...");
        lv_obj_set_style_text_color(d.search_label, C(color_text_mute), 0);
    } else {
        std::string query = model.download_query;
        if (search_focus)
            query.push_back('_');
        set_text(d.search_label, query);
        lv_obj_set_style_text_color(d.search_label, C(color_text), 0);
    }

    char results[32];
    std::snprintf(results, sizeof(results), "%02d %s", static_cast<int>(model.filtered.size()),
                  model.filtered.size() == 1 ? "RESULT" : "RESULTS");
    set_text(d.results, results);

    const bool empty = model.filtered.empty();
    set_visible(d.empty, empty);
    if (empty) {
        if (model.catalog_loading) {
            set_text(d.empty_title, "Loading catalog...");
            set_text(d.empty_body, "Fetching PSV_GAMES.tsv from nopaystation.com.");
        } else if (!model.catalog_error.empty() && !model.catalog_loaded) {
            set_text(d.empty_title, "Could not load catalog");
            set_text(d.empty_body, model.catalog_error);
        } else {
            set_text(d.empty_title, "No titles found");
            set_text(d.empty_body, "Try another region filter.");
        }
    }

    for (int i = 0; i < download_visible_rows; ++i)
        sync_row(model, i);

    const int count = static_cast<int>(model.filtered.size());
    const bool scrollable = count > download_visible_rows;
    set_visible(d.scroll_track, scrollable);
    set_visible(d.scroll_thumb, scrollable);
    if (scrollable) {
        constexpr float track_h = 320.0f;
        const float thumb_h =
            std::max(32.0f, track_h * download_visible_rows / static_cast<float>(count));
        const float max_scroll = static_cast<float>(count - download_visible_rows);
        const float thumb_y =
            92.0f + (track_h - thumb_h) * (model.download_scroll / max_scroll);
        set_size_if_changed(d.scroll_thumb, S(2.0f), S(thumb_h));
        set_pos_if_changed(d.scroll_thumb, S(622.0f), S(thumb_y));
    }
}
} // namespace launcher::next::ui
