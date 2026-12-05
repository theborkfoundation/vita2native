#pragma once

#include <cstdint>
#include <string>

namespace launcher::next
{
class Model;
}

namespace launcher::next::ui
{
bool initialize(float scale, std::string &error);
void shutdown();
void sync(const Model &model);
bool render(bool force = false);
const uint8_t *framebuffer();
int framebuffer_width();
int framebuffer_height();
} // namespace launcher::next::ui
