#include "ui_common.h"

#include "../icons.h"

#include <algorithm>
#include <string>

namespace launcher::next::ui
{
void build_options(OptionsWidgets &o, lv_obj_t *parent)
{
    o.layer = box(parent, 0, 0, screen_width, content_height, color_bg, LV_OPA_TRANSP);

    o.system_label = label(o.layer, 24, 20, "SYSTEM", fonts.mono_10, color_text_mute);
    set_letter_space(o.system_label, 2);

    {
        OptionRow &row = o.rows[0];
        row.root = box(o.layer, 24, 40, 592, 100, color_surface, 255, 6, 1, color_border);
        row.title = label(row.root, 20, 14, "Web UI", fonts.semibold_20, color_text);
        row.desc = label(row.root, 20, 48,
                         "Manage your library and import packages from a browser.",
                         fonts.body_15, color_text_dim, 470);
        row.toggle_track = box(row.root, 524, 37, 48, 26, 0x27272a, 255, 4);
        row.toggle_thumb = box(row.toggle_track, 4, 4, 18, 18, color_text_mute, 255, 3);
    }

    o.info_label = label(o.layer, 24, 160, "INFORMATION", fonts.mono_10, color_text_mute);
    set_letter_space(o.info_label, 2);

    {
        OptionRow &row = o.rows[1];
        row.root = box(o.layer, 24, 180, 592, 84, color_surface, 255, 6, 1, color_border);
        row.title =
            label(row.root, 20, 12, "About Vita2Native", fonts.semibold_20, color_text);
        row.desc = label(row.root, 20, 44, "Project, version and credits.", fonts.body_15,
                         color_text_dim, 470);
        row.chevron = label(row.root, 0, 0, icons::chevron_right, fonts.icon_18, color_text_mute);
        lv_obj_align(row.chevron, LV_ALIGN_RIGHT_MID, -S(20), 0);
    }

    lv_obj_t *note = label(o.layer, 24, 284, "Changes apply immediately.", fonts.body_14,
                           color_text_mute);
    (void)note;
}

void sync_options(const Model &model, uint32_t)
{
    OptionsWidgets &o = ui().options;

    for (int i = 0; i < 2; ++i) {
        OptionRow &row = o.rows[static_cast<size_t>(i)];
        const bool focused = i == model.options_index;
        style_card(row.root, focused);
    }

    OptionRow &web = o.rows[0];
    if (model.web_ui)
        set_text(web.desc, "Running at " + model.web_url);
    else
        set_text(web.desc, "Manage your library and import packages from a browser.");

    set_bg(web.toggle_track, model.web_ui ? color_accent : 0x27272a, 255);
    set_bg(web.toggle_thumb, model.web_ui ? color_bg : color_text_mute, 255);
    set_pos_if_changed(web.toggle_thumb, S(model.web_ui ? 26.0f : 4.0f), S(4.0f));

}
} // namespace launcher::next::ui
