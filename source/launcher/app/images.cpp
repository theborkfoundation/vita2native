#include "images.h"

#include "loader_mark_png.h"
#include "model.h"
#include "next_cover_0.h"
#include "next_cover_1.h"
#include "next_cover_2.h"
#include "next_cover_3.h"

#include <stb_image.h>
#include <stb_image_resize2.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <unordered_map>

namespace launcher::next::ui
{
namespace
{
struct Bitmap {
    std::vector<uint8_t> pixels;
    lv_image_dsc_t dsc{};
};

std::unordered_map<std::string, std::unique_ptr<Bitmap>> cache;

void finish_bitmap(Bitmap &out, int width, int height, const uint8_t *rgba)
{
    out.pixels.resize(static_cast<size_t>(width) * height * 4);
    for (int i = 0; i < width * height; ++i) {
        out.pixels[i * 4 + 0] = rgba[i * 4 + 2];
        out.pixels[i * 4 + 1] = rgba[i * 4 + 1];
        out.pixels[i * 4 + 2] = rgba[i * 4 + 0];
        out.pixels[i * 4 + 3] = rgba[i * 4 + 3];
    }
    out.dsc = {};
    out.dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    out.dsc.header.cf = LV_COLOR_FORMAT_ARGB8888;
    out.dsc.header.w = static_cast<uint32_t>(width);
    out.dsc.header.h = static_cast<uint32_t>(height);
    out.dsc.header.stride = static_cast<uint32_t>(width * 4);
    out.dsc.data_size = static_cast<uint32_t>(out.pixels.size());
    out.dsc.data = out.pixels.data();
}

bool resize_contain(const uint8_t *rgba, int iw, int ih, int target_w, int target_h, Bitmap &out)
{
    const float scale = std::min(static_cast<float>(target_w) / iw,
                                 static_cast<float>(target_h) / ih);
    const int width = std::max(1, static_cast<int>(std::lround(iw * scale)));
    const int height = std::max(1, static_cast<int>(std::lround(ih * scale)));
    std::vector<uint8_t> resized(static_cast<size_t>(width) * height * 4);
    if (!stbir_resize_uint8_linear(rgba, iw, ih, iw * 4, resized.data(), width, height,
                                   width * 4, STBIR_RGBA))
        return false;
    finish_bitmap(out, width, height, resized.data());
    return true;
}

bool resize_cover_square(const uint8_t *rgba, int iw, int ih, int target_w, int target_h,
                         Bitmap &out)
{
    const float scale = std::max(static_cast<float>(target_w) / iw,
                                 static_cast<float>(target_h) / ih);
    const int sw = std::max(target_w, static_cast<int>(std::lround(iw * scale)));
    const int sh = std::max(target_h, static_cast<int>(std::lround(ih * scale)));
    std::vector<uint8_t> scaled(static_cast<size_t>(sw) * sh * 4);
    if (!stbir_resize_uint8_linear(rgba, iw, ih, iw * 4, scaled.data(), sw, sh, sw * 4,
                                   STBIR_RGBA))
        return false;
    const int ox = std::max(0, (sw - target_w) / 2);
    const int oy = std::max(0, (sh - target_h) / 2);
    std::vector<uint8_t> cropped(static_cast<size_t>(target_w) * target_h * 4);
    for (int y = 0; y < target_h; ++y) {
        std::copy_n(scaled.data() + (static_cast<size_t>(oy + y) * sw + ox) * 4,
                    static_cast<size_t>(target_w) * 4,
                    cropped.data() + static_cast<size_t>(y) * target_w * 4);
    }
    finish_bitmap(out, target_w, target_h, cropped.data());
    return true;
}

const lv_image_dsc_t *cache_result(const std::string &key, Bitmap &&bitmap)
{
    auto owned = std::make_unique<Bitmap>(std::move(bitmap));
    const lv_image_dsc_t *dsc = &owned->dsc;
    cache.emplace(key, std::move(owned));
    return dsc;
}

const lv_image_dsc_t *from_memory(const std::string &key, const unsigned char *data, size_t size,
                                  int target_w, int target_h, bool cover, bool *ok = nullptr)
{
    if (ok)
        *ok = false;
    auto cached = cache.find(key);
    if (cached != cache.end())
        return &cached->second->dsc;

    int iw = 0, ih = 0, channels = 0;
    uint8_t *rgba = stbi_load_from_memory(data, static_cast<int>(size), &iw, &ih, &channels, 4);
    if (!rgba || iw <= 0 || ih <= 0) {
        if (rgba)
            stbi_image_free(rgba);
        return nullptr;
    }

    Bitmap bitmap;
    const bool resized = cover ? resize_cover_square(rgba, iw, ih, target_w, target_h, bitmap)
                               : resize_contain(rgba, iw, ih, target_w, target_h, bitmap);
    stbi_image_free(rgba);
    if (!resized)
        return nullptr;
    if (ok)
        *ok = true;
    return cache_result(key, std::move(bitmap));
}

const unsigned char *demo_image(int index, size_t &size)
{
    switch (index) {
    case 0:
        size = sizeof(next_cover_0);
        return next_cover_0;
    case 1:
        size = sizeof(next_cover_1);
        return next_cover_1;
    case 2:
        size = sizeof(next_cover_2);
        return next_cover_2;
    case 3:
        size = sizeof(next_cover_3);
        return next_cover_3;
    default:
        size = 0;
        return nullptr;
    }
}
} // namespace

const lv_image_dsc_t *loader_mark(int target_height)
{
    const int height = std::max(1, target_height);
    const int width = std::max(1, static_cast<int>(std::lround(76.0 * height / 37.0)));
    const std::string key = "mark:" + std::to_string(height);
    return from_memory(key, loader_mark_png, sizeof(loader_mark_png), width, height, false);
}


const lv_image_dsc_t *demo_art(int index, int target_w, int target_h)
{
    if (index < 0 || target_w <= 0 || target_h <= 0)
        return nullptr;
    size_t size = 0;
    const unsigned char *data = demo_image(index, size);
    if (!data)
        return nullptr;
    const std::string key = "demo:" + std::to_string(index) + ":" + std::to_string(target_w) +
                            "x" + std::to_string(target_h);
    return from_memory(key, data, size, target_w, target_h, true);
}

const lv_image_dsc_t *game_art(const Game &game, int target_w, int target_h)
{
    if (game.demo_art >= 0)
        return demo_art(game.demo_art, target_w, target_h);
    if (game.icon_path.empty() || target_w <= 0 || target_h <= 0)
        return nullptr;

    const std::string path = game.icon_path.string();
    std::string key =
        "path:" + path + ":" + std::to_string(target_w) + "x" + std::to_string(target_h);
    std::error_code ec;
    const auto mtime = std::filesystem::last_write_time(game.icon_path, ec);
    if (!ec) {
        key += ":";
        key += std::to_string(static_cast<long long>(mtime.time_since_epoch().count()));
        ec.clear();
        const auto file_size = std::filesystem::file_size(game.icon_path, ec);
        if (!ec)
            key += ":" + std::to_string(file_size);
    }
    auto cached = cache.find(key);
    if (cached != cache.end())
        return &cached->second->dsc;

    int iw = 0, ih = 0, channels = 0;
    uint8_t *rgba = stbi_load(path.c_str(), &iw, &ih, &channels, 4);
    if (!rgba || iw <= 0 || ih <= 0) {
        if (rgba)
            stbi_image_free(rgba);
        return nullptr;
    }
    Bitmap bitmap;
    const bool resized = resize_cover_square(rgba, iw, ih, target_w, target_h, bitmap);
    stbi_image_free(rgba);
    if (!resized)
        return nullptr;
    return cache_result(key, std::move(bitmap));
}

void clear_image_cache()
{
    cache.clear();
}
} // namespace launcher::next::ui
