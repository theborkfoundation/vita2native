#include "theme.h"

#include <algorithm>
#include <cmath>

#include "geist_medium.h"
#include "geist_mono_medium.h"
#include "geist_regular.h"
#include "geist_semibold.h"
#include "lucide_next_font.h"

namespace launcher::next::ui
{
float ui_scale = 1.0f;
Fonts fonts;

int32_t S(float value)
{
    return static_cast<int32_t>(std::lround(value * ui_scale));
}

int32_t S_border(float value)
{
    if (value <= 0.0f)
        return 0;
    return std::max<int32_t>(1, S(value));
}

lv_color_t C(uint32_t hex)
{
    return lv_color_hex(hex);
}

namespace
{
lv_font_t *make_font(const unsigned char *data, size_t size, int32_t px)
{
    return lv_tiny_ttf_create_data(data, size, S(static_cast<float>(px)));
}
} // namespace

bool init_fonts()
{
    fonts.body_11 = make_font(geist_regular, sizeof(geist_regular), 11);
    fonts.body_13 = make_font(geist_regular, sizeof(geist_regular), 13);
    fonts.body_14 = make_font(geist_regular, sizeof(geist_regular), 14);
    fonts.body_15 = make_font(geist_regular, sizeof(geist_regular), 15);
    fonts.body_16 = make_font(geist_regular, sizeof(geist_regular), 16);

    fonts.medium_11 = make_font(geist_medium, sizeof(geist_medium), 11);
    fonts.medium_12 = make_font(geist_medium, sizeof(geist_medium), 12);
    fonts.medium_14 = make_font(geist_medium, sizeof(geist_medium), 14);
    fonts.medium_16 = make_font(geist_medium, sizeof(geist_medium), 16);

    fonts.semibold_15 = make_font(geist_semibold, sizeof(geist_semibold), 15);
    fonts.semibold_17 = make_font(geist_semibold, sizeof(geist_semibold), 17);
    fonts.semibold_20 = make_font(geist_semibold, sizeof(geist_semibold), 20);
    fonts.semibold_22 = make_font(geist_semibold, sizeof(geist_semibold), 22);
    fonts.semibold_24 = make_font(geist_semibold, sizeof(geist_semibold), 24);
    fonts.semibold_28 = make_font(geist_semibold, sizeof(geist_semibold), 28);

    fonts.mono_8 = make_font(geist_mono_medium, sizeof(geist_mono_medium), 8);
    fonts.mono_9 = make_font(geist_mono_medium, sizeof(geist_mono_medium), 9);
    fonts.mono_10 = make_font(geist_mono_medium, sizeof(geist_mono_medium), 10);
    fonts.mono_11 = make_font(geist_mono_medium, sizeof(geist_mono_medium), 11);
    fonts.mono_12 = make_font(geist_mono_medium, sizeof(geist_mono_medium), 12);

    fonts.icon_12 = make_font(lucide_next_font, sizeof(lucide_next_font), 12);
    fonts.icon_14 = make_font(lucide_next_font, sizeof(lucide_next_font), 14);
    fonts.icon_16 = make_font(lucide_next_font, sizeof(lucide_next_font), 16);
    fonts.icon_18 = make_font(lucide_next_font, sizeof(lucide_next_font), 18);

    return fonts.body_11 && fonts.body_13 && fonts.body_14 && fonts.body_15 && fonts.body_16 &&
           fonts.medium_11 && fonts.medium_12 && fonts.medium_14 && fonts.medium_16 &&
           fonts.semibold_15 && fonts.semibold_17 && fonts.semibold_20 && fonts.semibold_22 &&
           fonts.semibold_24 && fonts.semibold_28 &&
           fonts.mono_8 && fonts.mono_9 && fonts.mono_10 && fonts.mono_11 && fonts.mono_12 &&
           fonts.icon_12 && fonts.icon_14 && fonts.icon_16 && fonts.icon_18;
}

void destroy_fonts()
{
    auto drop = [](lv_font_t *&font) {
        if (font) {
            lv_tiny_ttf_destroy(font);
            font = nullptr;
        }
    };
    drop(fonts.body_11);
    drop(fonts.body_13);
    drop(fonts.body_14);
    drop(fonts.body_15);
    drop(fonts.body_16);
    drop(fonts.medium_11);
    drop(fonts.medium_12);
    drop(fonts.medium_14);
    drop(fonts.medium_16);
    drop(fonts.semibold_15);
    drop(fonts.semibold_17);
    drop(fonts.semibold_20);
    drop(fonts.semibold_22);
    drop(fonts.semibold_24);
    drop(fonts.semibold_28);
    drop(fonts.mono_8);
    drop(fonts.mono_9);
    drop(fonts.mono_10);
    drop(fonts.mono_11);
    drop(fonts.mono_12);
    drop(fonts.icon_12);
    drop(fonts.icon_14);
    drop(fonts.icon_16);
    drop(fonts.icon_18);
}
} // namespace launcher::next::ui
