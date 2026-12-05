#pragma once

#include <cstdint>
#include <filesystem>
#include <vector>

#include <lvgl.h>

namespace launcher::next
{
struct Game;
}

namespace launcher::next::ui
{
/* Files are decoded once and cached at the pixel size the current scale needs. */
const lv_image_dsc_t *loader_mark(int target_height);
const lv_image_dsc_t *game_art(const Game &game, int target_w, int target_h);
const lv_image_dsc_t *demo_art(int index, int target_w, int target_h);
void clear_image_cache();
} // namespace launcher::next::ui
