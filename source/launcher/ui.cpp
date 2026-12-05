#include "ui.h"
#include "icons.h"
#include "logo.h"
#include "state.h"

#include <lvgl.h>
#include <stb_image.h>
#include <stb_image_resize2.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <list>
#include <memory>
#include <unordered_map>
#include <vector>

#include "inter_bold.h"
#include "inter_font.h"
#include "lucide_font.h"

namespace launcher::ui
{
namespace
{
float ui_scale = 1.0f;
int fb_w = screen_width;
int fb_h = screen_height;
int fb_stride = screen_width * 4;

lv_display_t *display = nullptr;
std::vector<uint8_t> framebuffer_data;
bool frame_flushed = false;

int32_t sc(float v)
{
    return static_cast<int32_t>(std::lround(v * ui_scale));
}

int32_t sc_border(float v)
{
    if (v <= 0.0f)
        return 0;
    return std::max<int32_t>(1, sc(v));
}

struct Fonts {
    lv_font_t *reg_14 = nullptr;
    lv_font_t *reg_16 = nullptr;
    lv_font_t *reg_18 = nullptr;
    lv_font_t *bold_12 = nullptr;
    lv_font_t *bold_14 = nullptr;
    lv_font_t *bold_16 = nullptr;
    lv_font_t *bold_18 = nullptr;
    lv_font_t *bold_20 = nullptr;
    lv_font_t *bold_22 = nullptr;
    lv_font_t *bold_24 = nullptr;
    lv_font_t *bold_26 = nullptr;
    lv_font_t *bold_28 = nullptr;
    lv_font_t *icon_14 = nullptr;
    lv_font_t *icon_18 = nullptr;
};
Fonts fonts;

struct CacheKey {
    std::string path;
    int w = 0;
    int h = 0;
    bool operator==(const CacheKey &other) const
    {
        return w == other.w && h == other.h && path == other.path;
    }
};

struct CacheKeyHash {
    size_t operator()(const CacheKey &k) const
    {
        const size_t h1 = std::hash<std::string>{}(k.path);
        const size_t h2 = std::hash<int>{}(k.w) ^ (std::hash<int>{}(k.h) << 1);
        return h1 ^ (h2 + 0x9e3779b9 + (h1 << 6) + (h1 >> 2));
    }
};

constexpr size_t image_cache_limit = 48;

/* Game settings rows and note fit above the footer. */
constexpr float settings_row_top = 104.0f;
constexpr float settings_row_height = 65.0f;
constexpr float settings_row_step = 69.0f;
constexpr float settings_note_top = 388.0f;
std::list<CacheKey> image_lru;
std::unordered_map<CacheKey, std::pair<std::shared_ptr<ImageBuffer>, std::list<CacheKey>::iterator>,
                   CacheKeyHash>
    image_cache;

ImageBuffer custom_logo_header;
ImageBuffer custom_logo_splash;
ImageBuffer icon_dpad;
ImageBuffer icon_key_a;
ImageBuffer icon_key_b;

struct BrandWidgets {
    lv_obj_t *box = nullptr;
    lv_obj_t *img = nullptr;
    lv_obj_t *outline = nullptr;
    lv_obj_t *line = nullptr;
    std::array<lv_point_precise_t, 5> points{};
};

struct GameCardWidgets {
    lv_obj_t *root = nullptr;
    lv_obj_t *img = nullptr;
    lv_obj_t *fallback_id = nullptr;
    lv_obj_t *grad = nullptr;
    lv_obj_t *title = nullptr;
    lv_obj_t *border = nullptr;
    std::shared_ptr<ImageBuffer> art_ref;
};

struct ActionCard {
    lv_obj_t *root = nullptr;
    lv_obj_t *icon_box = nullptr;
    lv_obj_t *title = nullptr;
    lv_obj_t *subtitle = nullptr;
    lv_obj_t *arrow = nullptr;
    lv_obj_t *border = nullptr;
};

struct WebUICard {
    lv_obj_t *root = nullptr;
    lv_obj_t *icon_box = nullptr;
    lv_obj_t *icon_label = nullptr;
    lv_obj_t *title = nullptr;
    lv_obj_t *subtitle = nullptr;
    lv_obj_t *url = nullptr;
    lv_obj_t *badge = nullptr;
    lv_obj_t *badge_label = nullptr;
    lv_obj_t *border = nullptr;
};

struct ScreenshotCard {
    lv_obj_t *root = nullptr;
    lv_obj_t *img = nullptr;
    lv_obj_t *border = nullptr;
    std::shared_ptr<ImageBuffer> art_ref;
};

struct GameSettingRow {
    lv_obj_t *root = nullptr;
    lv_obj_t *title = nullptr;
    lv_obj_t *subtitle = nullptr;
    lv_obj_t *switch_track = nullptr;
    lv_obj_t *switch_thumb = nullptr;
    /* The MSAA row is a mode, drawn as a pill that cycles Auto/On/Off where
       the other rows put their switch. */
    lv_obj_t *mode_pill = nullptr;
    lv_obj_t *mode_label = nullptr;
    lv_obj_t *border = nullptr;
};

struct MetaPairsWidgets {
    lv_obj_t *row = nullptr;
    lv_obj_t *id_label = nullptr;
    lv_obj_t *region_label = nullptr;
    lv_obj_t *size_label = nullptr;
};

struct DownloadRow {
    lv_obj_t *root = nullptr;
    lv_obj_t *title = nullptr;
    MetaPairsWidgets meta;
    lv_obj_t *badge = nullptr;
    lv_obj_t *badge_label = nullptr;
    lv_obj_t *border = nullptr;
};

struct DownloadModalWidgets {
    lv_obj_t *backdrop = nullptr;
    lv_obj_t *card = nullptr;
    lv_obj_t *title = nullptr;
    MetaPairsWidgets meta;
    lv_obj_t *body = nullptr;
    lv_obj_t *bar_track = nullptr;
    lv_obj_t *bar_fill = nullptr;
    lv_obj_t *confirm_icon = nullptr;
    lv_obj_t *confirm_label = nullptr;
    lv_obj_t *cancel_icon = nullptr;
    lv_obj_t *cancel_label = nullptr;
};

struct OskKeyWidget {
    lv_obj_t *box = nullptr;
    lv_obj_t *label = nullptr;
    lv_obj_t *hint_box = nullptr;
    lv_obj_t *hint_label = nullptr;
};

struct OskModalWidgets {
    lv_obj_t *backdrop = nullptr;
    lv_obj_t *card = nullptr;
    lv_obj_t *input_box = nullptr;
    lv_obj_t *input_label = nullptr;
    std::array<std::array<OskKeyWidget, 10>, 4> char_keys;
    std::array<OskKeyWidget, 4> action_keys;
};

struct ConfirmModal {
    lv_obj_t *backdrop = nullptr;
    lv_obj_t *card = nullptr;
    lv_obj_t *title = nullptr;
    lv_obj_t *message = nullptr;
    lv_obj_t *confirm_icon = nullptr;
    lv_obj_t *confirm_label = nullptr;
    lv_obj_t *cancel_icon = nullptr;
    lv_obj_t *cancel_label = nullptr;
};

struct ToastOverlay {
    lv_obj_t *root = nullptr;
    lv_obj_t *icon = nullptr;
    lv_obj_t *label = nullptr;
    int32_t width = 0;
};

struct Widgets {
    lv_obj_t *root = nullptr;

    lv_obj_t *error_layer = nullptr;
    lv_obj_t *error_body = nullptr;

    lv_obj_t *splash_layer = nullptr;
    BrandWidgets splash_brand;
    lv_obj_t *splash_track = nullptr;
    lv_obj_t *splash_fill = nullptr;

    lv_obj_t *main_layer = nullptr;
    lv_obj_t *bg_tint = nullptr;
    lv_obj_t *bg_grad = nullptr;

    lv_obj_t *header_layer = nullptr;
    BrandWidgets header_brand;
    lv_obj_t *header_screen = nullptr;

    lv_obj_t *home_layer = nullptr;
    lv_obj_t *home_heading = nullptr;
    lv_obj_t *home_carousel = nullptr;
    lv_obj_t *home_empty = nullptr;
    std::vector<GameCardWidgets> recent_cards;
    std::array<ActionCard, 3> action_cards;

    lv_obj_t *all_layer = nullptr;
    lv_obj_t *all_heading = nullptr;
    lv_obj_t *all_count = nullptr;
    lv_obj_t *all_viewport = nullptr;
    lv_obj_t *all_empty = nullptr;
    lv_obj_t *all_scrollbar_track = nullptr;
    lv_obj_t *all_scrollbar_thumb = nullptr;
    std::vector<GameCardWidgets> all_cards;

    lv_obj_t *web_layer = nullptr;
    lv_obj_t *web_subtitle = nullptr;
    WebUICard web_card;

    lv_obj_t *dl_layer = nullptr;
    lv_obj_t *dl_search_box = nullptr;
    lv_obj_t *dl_search_label = nullptr;
    lv_obj_t *dl_search_count = nullptr;
    lv_obj_t *dl_search_border = nullptr;
    lv_obj_t *dl_region_btn = nullptr;
    lv_obj_t *dl_region_label = nullptr;
    lv_obj_t *dl_region_border = nullptr;
    lv_obj_t *dl_refresh_btn = nullptr;
    lv_obj_t *dl_refresh_label = nullptr;
    lv_obj_t *dl_refresh_border = nullptr;
    lv_obj_t *dl_empty_box = nullptr;
    lv_obj_t *dl_empty_title = nullptr;
    lv_obj_t *dl_empty_sub = nullptr;
    lv_obj_t *dl_scrollbar_track = nullptr;
    lv_obj_t *dl_scrollbar_thumb = nullptr;
    std::array<DownloadRow, 5> dl_rows;
    OskModalWidgets dl_osk;
    DownloadModalWidgets dl_modal;

    lv_obj_t *info_layer = nullptr;
    lv_obj_t *info_icon_card = nullptr;
    lv_obj_t *info_icon_img = nullptr;
    lv_obj_t *info_icon_fallback = nullptr;
    lv_obj_t *info_icon_border = nullptr;
    std::shared_ptr<ImageBuffer> info_icon_ref;
    lv_obj_t *info_badges = nullptr;
    lv_obj_t *info_badge_id = nullptr;
    lv_obj_t *info_badge_id_label = nullptr;
    lv_obj_t *info_badge_cat = nullptr;
    lv_obj_t *info_badge_cat_label = nullptr;
    lv_obj_t *info_badge_rating = nullptr;
    lv_obj_t *info_badge_rating_label = nullptr;
    lv_obj_t *info_desc = nullptr;
    lv_obj_t *info_play_btn = nullptr;
    lv_obj_t *info_play_label = nullptr;
    lv_obj_t *info_settings_btn = nullptr;
    lv_obj_t *info_settings_label = nullptr;
    lv_obj_t *info_shot_heading = nullptr;
    lv_obj_t *info_shot_count = nullptr;
    lv_obj_t *info_shot_empty = nullptr;
    lv_obj_t *info_shot_strip = nullptr;
    std::vector<ScreenshotCard> info_shots;

    lv_obj_t *settings_layer = nullptr;
    lv_obj_t *settings_subtitle = nullptr;
    lv_obj_t *settings_file_badge = nullptr;
    lv_obj_t *settings_file_label = nullptr;
    std::array<GameSettingRow, State::game_setting_count> settings_rows;
    lv_obj_t *settings_note = nullptr;

    lv_obj_t *footer_layer = nullptr;
    lv_obj_t *footer_select_icon = nullptr;
    lv_obj_t *footer_select_label = nullptr;
    lv_obj_t *footer_back_icon = nullptr;
    lv_obj_t *footer_back_label = nullptr;

    ToastOverlay toast;
    ConfirmModal confirm_modal;

    std::deque<lv_grad_dsc_t> gradients;
};
Widgets ui_objs;

enum class ViewMode { None, Error, Splash, Home, AllGames, Downloader, WebUI, GameInfo, GameSettings };
ViewMode last_mode = ViewMode::None;
ConfirmKind last_confirm = ConfirmKind::None;
int last_games_revision = -1;
std::string last_config_error;
std::string last_header_text;
int last_all_focus = -1;
int all_scroll_row = 0;
bool last_web_running = false;
std::string last_web_url;
int last_dl_revision = -1;
int last_dl_filter_rev = -1;
int last_dl_games_rev = -1;
int last_dl_selected = -1;
DownloadFocus last_dl_focus = DownloadFocus::List;
int last_dl_region = -1;
bool last_dl_loading = false;
std::string last_dl_error;
std::string last_dl_query;
int dl_scroll_row = 0;
bool last_osk_open = false;
int last_osk_row = -1;
int last_osk_col = -1;
DownloadModal last_dl_modal = DownloadModal::None;
int last_dl_prog_rev = -1;
bool last_dl_cancelling = false;
int last_info_game = -1;
int last_info_revision = -1;
GameInfoFocus last_info_focus = GameInfoFocus::Play;
int last_info_shot_idx = -1;
int info_shot_scroll = 0;
int last_settings_game = -1;
int last_settings_revision = -1;
int last_settings_focus = -1;
/*
 * Boxart slot on the game info page: the icon is PS Vita's 128x128, so it is
 * drawn at that size rather than squeezed into a smaller card, top-aligned
 * with the badges row. Its bottom edge is where the PLAY/GAME SETTINGS row
 * starts, which is why those buttons sit at y=198.
 */
constexpr float info_icon_slot_x = 25.0f;
constexpr float info_icon_slot_y = 70.0f;
constexpr float info_icon_slot_w = 128.0f;
constexpr float info_icon_slot_h = 128.0f;
/*
 * The right column stacks its parts: badges, description, then the action row.
 * The description keeps its own height (up to four lines) and the buttons
 * follow it, so the row never floats away from the text it belongs to, and
 * both buttons span the column instead of stopping short of its right edge.
 */
constexpr float info_desc_x = 162.0f;
constexpr float info_desc_y = 104.0f;
constexpr float info_desc_w = 453.0f;
constexpr float info_desc_max_h = 76.0f;
constexpr float info_btn_gap = 12.0f;
constexpr float info_btn_gap_x = 13.0f;
constexpr float info_btn_h = 36.0f;
constexpr float info_btn_w = (info_desc_w - info_btn_gap_x) * 0.5f;
float info_icon_x = info_icon_slot_x;
float info_icon_y = info_icon_slot_y;
std::string last_toast_text;
ToastKind last_toast_kind = ToastKind::Info;
std::string last_footer_select;
std::string last_footer_back;

lv_color_t rgb(int r, int g, int b)
{
    return lv_color_make(static_cast<uint8_t>(r), static_cast<uint8_t>(g), static_cast<uint8_t>(b));
}

float ease_out(float t)
{
    t = std::clamp(t, 0.0f, 1.0f);
    return 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t);
}

float entrance(const State &a, Uint32 now, int delay = 0)
{
    return ease_out((static_cast<float>(now - a.screen_start) - delay) / 360.0f);
}

lv_opa_t opa_from_float(float alpha)
{
    return static_cast<lv_opa_t>(std::clamp(std::lround(alpha * 255.0f), 0L, 255L));
}

void remove_interaction_flags(lv_obj_t *obj)
{
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_CLICKABLE);
}

void init_clean_obj(lv_obj_t *obj, float x, float y, float w, float h)
{
    lv_obj_remove_style_all(obj);
    remove_interaction_flags(obj);
    lv_obj_set_pos(obj, sc(x), sc(y));
    lv_obj_set_size(obj, sc(w), sc(h));
}

lv_obj_t *make_box(lv_obj_t *parent, float x, float y, float w, float h, lv_color_t color,
                   lv_opa_t opa, float radius = 0)
{
    lv_obj_t *obj = lv_obj_create(parent);
    init_clean_obj(obj, x, y, w, h);
    lv_obj_set_style_bg_color(obj, color, 0);
    lv_obj_set_style_bg_opa(obj, opa, 0);
    lv_obj_set_style_radius(obj, sc(radius), 0);
    return obj;
}

void set_vertical_gradient(lv_obj_t *obj, lv_color_t top_c, lv_opa_t top_opa, lv_color_t bot_c,
                           lv_opa_t bot_opa)
{
    lv_grad_dsc_t &grad = ui_objs.gradients.emplace_back();
    grad = {};
    grad.dir = LV_GRAD_DIR_VER;
    grad.stops_count = 2;
    grad.stops[0].color = top_c;
    grad.stops[0].opa = top_opa;
    grad.stops[0].frac = 0;
    grad.stops[1].color = bot_c;
    grad.stops[1].opa = bot_opa;
    grad.stops[1].frac = 255;
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_grad(obj, &grad, 0);
}

lv_obj_t *make_gradient(lv_obj_t *parent, float x, float y, float w, float h, lv_color_t top_c,
                        lv_opa_t top_opa, lv_color_t bot_c, lv_opa_t bot_opa)
{
    lv_obj_t *obj = lv_obj_create(parent);
    init_clean_obj(obj, x, y, w, h);
    set_vertical_gradient(obj, top_c, top_opa, bot_c, bot_opa);
    return obj;
}

lv_obj_t *make_label(lv_obj_t *parent, float x, float y, const char *text, const lv_font_t *font,
                     lv_color_t color, float max_w = 0)
{
    lv_obj_t *lbl = lv_label_create(parent);
    lv_obj_remove_style_all(lbl);
    remove_interaction_flags(lbl);
    lv_obj_set_pos(lbl, sc(x), sc(y));
    lv_obj_set_style_text_font(lbl, font, 0);
    lv_obj_set_style_text_color(lbl, color, 0);
    if (max_w > 0) {
        lv_obj_set_width(lbl, sc(max_w));
        lv_label_set_long_mode(lbl, LV_LABEL_LONG_MODE_CLIP);
    } else {
        lv_obj_set_width(lbl, LV_SIZE_CONTENT);
    }
    lv_label_set_text(lbl, text);
    return lbl;
}

lv_obj_t *make_centered_label(lv_obj_t *parent, const char *text, const lv_font_t *font,
                              lv_color_t color)
{
    lv_obj_t *lbl = lv_label_create(parent);
    lv_obj_remove_style_all(lbl);
    remove_interaction_flags(lbl);
    lv_obj_set_style_text_font(lbl, font, 0);
    lv_obj_set_style_text_color(lbl, color, 0);
    lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(lbl, text);
    lv_obj_center(lbl);
    return lbl;
}

void init_argb8888_buffer(ImageBuffer &out, int width, int height, const uint8_t *rgba,
                          bool opaque)
{
    out.pixels.resize(static_cast<size_t>(width) * height * 4);
    for (int i = 0; i < width * height; ++i) {
        out.pixels[i * 4 + 0] = rgba[i * 4 + 2];
        out.pixels[i * 4 + 1] = rgba[i * 4 + 1];
        out.pixels[i * 4 + 2] = rgba[i * 4 + 0];
        out.pixels[i * 4 + 3] = opaque ? 255 : rgba[i * 4 + 3];
    }
    out.dsc = {};
    out.dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    out.dsc.header.cf = opaque ? LV_COLOR_FORMAT_XRGB8888 : LV_COLOR_FORMAT_ARGB8888;
    out.dsc.header.w = static_cast<uint32_t>(width);
    out.dsc.header.h = static_cast<uint32_t>(height);
    out.dsc.header.stride = static_cast<uint32_t>(width * 4);
    out.dsc.data_size = static_cast<uint32_t>(out.pixels.size());
    out.dsc.data = out.pixels.data();
}

bool resize_argb8888_contain(const ImageBuffer &src, int box_size, ImageBuffer &out)
{
    if (!src.valid())
        return false;
    const float sw = static_cast<float>(src.dsc.header.w);
    const float sh = static_cast<float>(src.dsc.header.h);
    const float scale = std::min(box_size / sw, box_size / sh);
    const int dst_w = std::max(1, static_cast<int>(std::round(sw * scale)));
    const int dst_h = std::max(1, static_cast<int>(std::round(sh * scale)));
    out.pixels.resize(static_cast<size_t>(dst_w) * dst_h * 4);
    if (!stbir_resize_uint8_linear(src.pixels.data(), static_cast<int>(src.dsc.header.w),
                                   static_cast<int>(src.dsc.header.h),
                                   static_cast<int>(src.dsc.header.stride), out.pixels.data(),
                                   dst_w, dst_h, dst_w * 4, STBIR_BGRA)) {
        out.reset();
        return false;
    }
    out.dsc = {};
    out.dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    out.dsc.header.cf = LV_COLOR_FORMAT_ARGB8888;
    out.dsc.header.w = static_cast<uint32_t>(dst_w);
    out.dsc.header.h = static_cast<uint32_t>(dst_h);
    out.dsc.header.stride = static_cast<uint32_t>(dst_w * 4);
    out.dsc.data_size = static_cast<uint32_t>(out.pixels.size());
    out.dsc.data = out.pixels.data();
    return true;
}

bool make_cover_variant(const uint8_t *rgba, int iw, int ih, int tw, int th, ImageBuffer &out)
{
    const float scale = std::max(static_cast<float>(tw) / iw, static_cast<float>(th) / ih);
    const int sw = std::max(tw, static_cast<int>(std::round(iw * scale)));
    const int sh = std::max(th, static_cast<int>(std::round(ih * scale)));
    std::vector<uint8_t> scaled(static_cast<size_t>(sw) * sh * 4);
    if (!stbir_resize_uint8_linear(rgba, iw, ih, iw * 4, scaled.data(), sw, sh, sw * 4,
                                   STBIR_RGBA))
        return false;
    const int ox = std::max(0, (sw - tw) / 2);
    const int oy = std::max(0, (sh - th) / 2);
    std::vector<uint8_t> cropped(static_cast<size_t>(tw) * th * 4);
    for (int y = 0; y < th; ++y) {
        std::memcpy(cropped.data() + static_cast<size_t>(y) * tw * 4,
                    scaled.data() + (static_cast<size_t>(oy + y) * sw + ox) * 4,
                    static_cast<size_t>(tw) * 4);
    }
    init_argb8888_buffer(out, tw, th, cropped.data(), true);
    return true;
}

std::shared_ptr<ImageBuffer> get_cached_image(const fs::path &path, int target_w, int target_h)
{
    if (path.empty())
        return nullptr;
    const CacheKey key{ path.string(), target_w, target_h };
    auto it = image_cache.find(key);
    if (it != image_cache.end()) {
        image_lru.splice(image_lru.begin(), image_lru, it->second.second);
        return it->second.first;
    }

    int iw = 0, ih = 0, ch = 0;
    stbi_uc *rgba = stbi_load(key.path.c_str(), &iw, &ih, &ch, 4);
    if (!rgba || iw <= 0 || ih <= 0) {
        if (rgba)
            stbi_image_free(rgba);
        return nullptr;
    }

    auto buf = std::make_shared<ImageBuffer>();
    const bool ok = make_cover_variant(rgba, iw, ih, target_w, target_h, *buf);
    stbi_image_free(rgba);
    if (!ok)
        return nullptr;

    image_lru.push_front(key);
    image_cache[key] = { buf, image_lru.begin() };
    while (image_lru.size() > image_cache_limit) {
        const CacheKey &oldest = image_lru.back();
        image_cache.erase(oldest);
        image_lru.pop_back();
    }
    return buf;
}

std::filesystem::path game_card_art(const GameEntry &g)
{
    return !g.art.empty() ? g.art : g.icon;
}

std::filesystem::path game_info_icon(const GameEntry &g)
{
    return !g.icon.empty() ? g.icon : g.art;
}

bool probe_image_size(const fs::path &path, int &w, int &h)
{
    if (path.empty())
        return false;
    return stbi_info(path.string().c_str(), &w, &h, nullptr) != 0 && w > 0 && h > 0;
}

void build_footer_icon(ImageBuffer &out, char kind, int size)
{
    static constexpr const char *kDpadSvg =
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 22 22'>"
        "<circle cx='11' cy='11' r='11' fill='#d6e8ed'/>"
        "<path fill='#12232c' fill-rule='evenodd' "
        "d='M8.5 3h5v5.5H19v5h-5.5V19h-5v-5.5H3v-5h5.5V3z "
        "M11 9.8a1.2 1.2 0 1 0 0 2.4a1.2 1.2 0 1 0 0-2.4z'/>"
        "</svg>";
    static constexpr const char *kButtonASvg =
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 22 22'>"
        "<circle cx='11' cy='11' r='11' fill='#d6e8ed'/>"
        "<path fill='none' stroke='#12232c' stroke-width='1.5' stroke-linecap='round' "
        "stroke-linejoin='round' d='M7.2 15.5L11 6.5L14.8 15.5M8.7 12.1H13.3'/>"
        "</svg>";
    static constexpr const char *kButtonBSvg =
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 22 22'>"
        "<circle cx='11' cy='11' r='11' fill='#d6e8ed'/>"
        "<path fill='none' stroke='#12232c' stroke-width='1.5' stroke-linecap='round' "
        "stroke-linejoin='round' "
        "d='M7.8 6.5V15.5H11.5C15.5 15.5 15.5 11 11.5 11H7.8M7.8 6.5H11.5C15.1 6.5 15.1 11 11.5 11'/>"
        "</svg>";
    const char *svg = kind == 'D' ? kDpadSvg : (kind == 'A' ? kButtonASvg : kButtonBSvg);
    load_svg_icon(svg, size, size, out);
}

void build_brand(BrandWidgets &b, lv_obj_t *parent, float x, float y, float size,
                 const ImageBuffer &custom_logo)
{
    b.box = lv_obj_create(parent);
    init_clean_obj(b.box, x, y, size, size);
    if (custom_logo.valid()) {
        b.img = lv_image_create(b.box);
        lv_obj_remove_style_all(b.img);
        remove_interaction_flags(b.img);
        lv_image_set_src(b.img, &custom_logo.dsc);
        lv_obj_center(b.img);
        return;
    }
    b.outline = make_box(b.box, 0, 0, size, size, rgb(0, 0, 0), LV_OPA_TRANSP, 5);
    lv_obj_set_style_border_color(b.outline, rgb(238, 246, 250), 0);
    lv_obj_set_style_border_opa(b.outline, 220, 0);
    lv_obj_set_style_border_width(b.outline, sc_border(1.2f), 0);

    const float px_size = size * ui_scale;
    b.points = { {
        { static_cast<lv_value_precise_t>(std::lround(px_size * 0.20f)),
          static_cast<lv_value_precise_t>(std::lround(px_size * 0.27f)) },
        { static_cast<lv_value_precise_t>(std::lround(px_size * 0.38f)),
          static_cast<lv_value_precise_t>(std::lround(px_size * 0.73f)) },
        { static_cast<lv_value_precise_t>(std::lround(px_size * 0.50f)),
          static_cast<lv_value_precise_t>(std::lround(px_size * 0.45f)) },
        { static_cast<lv_value_precise_t>(std::lround(px_size * 0.62f)),
          static_cast<lv_value_precise_t>(std::lround(px_size * 0.73f)) },
        { static_cast<lv_value_precise_t>(std::lround(px_size * 0.80f)),
          static_cast<lv_value_precise_t>(std::lround(px_size * 0.27f)) },
    } };
    b.line = lv_line_create(b.box);
    init_clean_obj(b.line, 0, 0, size, size);
    lv_line_set_points(b.line, b.points.data(), static_cast<uint32_t>(b.points.size()));
    lv_obj_set_style_line_color(b.line, rgb(255, 255, 255), 0);
    lv_obj_set_style_line_width(b.line, std::max<int32_t>(1, std::lround(px_size * 0.07f)), 0);
    lv_obj_set_style_line_rounded(b.line, false, 0);
}

GameCardWidgets build_game_card(lv_obj_t *parent, float x, float y, float w, float h,
                                const GameEntry &game, const lv_font_t *font, float label_x,
                                float label_y, float label_max_w, lv_opa_t grad_end_opa)
{
    GameCardWidgets c;
    c.root = make_gradient(parent, x, y, w, h, rgb(32, 54, 68), 255, rgb(14, 26, 36), 255);
    lv_obj_set_style_radius(c.root, sc(5), 0);
    lv_obj_set_style_clip_corner(c.root, true, 0);

    c.art_ref = get_cached_image(game_card_art(game), sc(w), sc(h));
    c.img = lv_image_create(c.root);
    init_clean_obj(c.img, 0, 0, w, h);
    if (c.art_ref && c.art_ref->valid()) {
        lv_image_set_src(c.img, &c.art_ref->dsc);
    } else {
        lv_obj_add_flag(c.img, LV_OBJ_FLAG_HIDDEN);
        c.fallback_id = make_label(c.root, 0, 0, game.title_id.c_str(), fonts.bold_20,
                                   rgb(159, 190, 201));
        lv_obj_set_style_text_opa(c.fallback_id, 65, 0);
        lv_obj_align(c.fallback_id, LV_ALIGN_CENTER, 0, -sc(10));
    }

    if (h == 136) {
        c.grad = make_gradient(c.root, 0, 65, w, 71, rgb(8, 15, 21), 0, rgb(8, 15, 21),
                               grad_end_opa);
    } else {
        c.grad = make_gradient(c.root, 0, h - 75, w, 75, rgb(8, 15, 21), 0, rgb(8, 15, 21),
                               grad_end_opa);
    }

    c.title = make_label(c.root, label_x, label_y, game.name.c_str(), font, rgb(255, 255, 255),
                         label_max_w);
    lv_obj_set_height(c.title, lv_font_get_line_height(font));
    lv_label_set_long_mode(c.title, LV_LABEL_LONG_MODE_DOTS);

    c.border = make_box(c.root, 0, 0, w, h, rgb(0, 0, 0), LV_OPA_TRANSP, 5);
    lv_obj_set_style_border_color(c.border, rgb(255, 255, 255), 0);
    lv_obj_set_style_border_opa(c.border, 60, 0);
    lv_obj_set_style_border_width(c.border, sc_border(1), 0);
    return c;
}

void create_confirm_modal(ConfirmModal &m, lv_obj_t *parent)
{
    m.backdrop = make_box(parent, 0, 0, screen_width, screen_height, rgb(6, 13, 19), 185);
    m.card = make_box(m.backdrop, 110, 152, 420, 176, rgb(20, 35, 45), 250, 8);
    lv_obj_set_style_border_color(m.card, rgb(195, 222, 230), 0);
    lv_obj_set_style_border_opa(m.card, 110, 0);
    lv_obj_set_style_border_width(m.card, sc_border(1), 0);

    m.title = make_label(m.card, 24, 22, "", fonts.bold_22, rgb(248, 251, 253), 372);
    m.message = make_label(m.card, 24, 58, "", fonts.reg_16, rgb(174, 193, 201), 372);
    lv_label_set_long_mode(m.message, LV_LABEL_LONG_MODE_WRAP);

    m.confirm_icon = lv_image_create(m.card);
    init_clean_obj(m.confirm_icon, 0, 124, 22, 22);
    lv_image_set_src(m.confirm_icon, &icon_key_a.dsc);
    m.confirm_label = make_label(m.card, 0, 126, "", fonts.bold_16, rgb(225, 237, 240));

    m.cancel_icon = lv_image_create(m.card);
    init_clean_obj(m.cancel_icon, 0, 124, 22, 22);
    lv_image_set_src(m.cancel_icon, &icon_key_b.dsc);
    m.cancel_label = make_label(m.card, 0, 126, "", fonts.bold_16, rgb(225, 237, 240));

    lv_obj_add_flag(m.backdrop, LV_OBJ_FLAG_HIDDEN);
}

void layout_modal_actions(ConfirmModal &m, const char *confirm_text, const char *cancel_text)
{
    lv_label_set_text(m.confirm_label, confirm_text);
    lv_label_set_text(m.cancel_label, cancel_text);
    lv_point_t confirm_sz{}, cancel_sz{};
    lv_text_get_size(&confirm_sz, confirm_text, fonts.bold_16, 0, 0, LV_COORD_MAX,
                     LV_TEXT_FLAG_NONE);
    lv_text_get_size(&cancel_sz, cancel_text, fonts.bold_16, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);

    const int32_t icon_w = sc(22);
    const int32_t icon_gap = sc(8);
    const int32_t pair_gap = sc(22);
    const int32_t right_edge = sc(396);
    const int32_t y_icon = sc(124);
    const int32_t y_label = sc(126);

    const int32_t cancel_x = right_edge - (icon_w + icon_gap + cancel_sz.x);
    const int32_t confirm_x = cancel_x - pair_gap - (icon_w + icon_gap + confirm_sz.x);

    lv_obj_set_pos(m.confirm_icon, confirm_x, y_icon);
    lv_obj_set_pos(m.confirm_label, confirm_x + icon_w + icon_gap, y_label);
    lv_obj_set_pos(m.cancel_icon, cancel_x, y_icon);
    lv_obj_set_pos(m.cancel_label, cancel_x + icon_w + icon_gap, y_label);
}

void set_confirm_modal(ConfirmModal &m, bool visible, const char *title, const char *message,
                       const char *confirm_text, const char *cancel_text)
{
    if (!visible) {
        lv_obj_add_flag(m.backdrop, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_label_set_text(m.title, title);
    lv_label_set_text(m.message, message);
    layout_modal_actions(m, confirm_text, cancel_text);
    lv_obj_clear_flag(m.backdrop, LV_OBJ_FLAG_HIDDEN);
}

MetaPairsWidgets make_meta_pairs(lv_obj_t *parent, float x, float y, float w, const lv_font_t *text_font,
                                 lv_color_t icon_color, lv_color_t text_color)
{
    MetaPairsWidgets m;
    m.row = lv_obj_create(parent);
    init_clean_obj(m.row, x, y, w, 20);
    lv_obj_set_flex_flow(m.row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(m.row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(m.row, sc(14), 0);

    auto add_pair = [&](const char *glyph, lv_obj_t *&val_out) {
        lv_obj_t *pair = lv_obj_create(m.row);
        lv_obj_remove_style_all(pair);
        remove_interaction_flags(pair);
        lv_obj_set_size(pair, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(pair, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(pair, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                              LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(pair, sc(5), 0);
        make_label(pair, 0, 0, glyph, fonts.icon_14, icon_color);
        val_out = make_label(pair, 0, 0, "", text_font, text_color);
    };

    add_pair(icons::tag, m.id_label);
    add_pair(icons::globe, m.region_label);
    add_pair(icons::hard_drive, m.size_label);
    return m;
}

void update_meta_pairs(MetaPairsWidgets &m, const NpsEntry &entry)
{
    lv_label_set_text(m.id_label, entry.title_id.c_str());
    lv_label_set_text(m.region_label, entry.region.c_str());
    const std::string size_text = format_byte_size(entry.file_size);
    lv_label_set_text(m.size_label, size_text.c_str());
}

struct ToastAppearance {
    const char *glyph;
    lv_color_t accent;
};

ToastAppearance toast_appearance(ToastKind kind)
{
    switch (kind) {
    case ToastKind::Success:
        return { icons::circle_check, rgb(98, 212, 148) };
    case ToastKind::Warning:
        return { icons::triangle_alert, rgb(240, 194, 92) };
    case ToastKind::Error:
        return { icons::circle_x, rgb(236, 114, 114) };
    case ToastKind::Info:
    default:
        return { icons::info, rgb(106, 198, 222) };
    }
}

void create_toast(ToastOverlay &t, lv_obj_t *parent)
{
    t.root = make_box(parent, 0, 384, 200, 38, rgb(16, 30, 40), 245, 19);
    lv_obj_set_style_border_color(t.root, rgb(106, 198, 222), 0);
    lv_obj_set_style_border_opa(t.root, 185, 0);
    lv_obj_set_style_border_width(t.root, sc_border(1), 0);
    t.icon = make_label(t.root, 14, 10, "", fonts.icon_18, rgb(106, 198, 222));
    t.label = make_label(t.root, 40, 9, "", fonts.reg_16, rgb(236, 245, 248), 520);
    lv_obj_set_height(t.label, lv_font_get_line_height(fonts.reg_16));
    lv_label_set_long_mode(t.label, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_add_flag(t.root, LV_OBJ_FLAG_HIDDEN);
}

void create_ui_tree()
{
    ui_objs.root = lv_screen_active();
    lv_obj_remove_style_all(ui_objs.root);
    lv_obj_clear_flag(ui_objs.root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(ui_objs.root, rgb(10, 19, 27), 0);
    lv_obj_set_style_bg_opa(ui_objs.root, LV_OPA_COVER, 0);

    // Config error screen
    ui_objs.error_layer = make_gradient(ui_objs.root, 0, 0, screen_width, screen_height,
                                        rgb(43, 64, 73), 255, rgb(7, 13, 20), 255);
    make_label(ui_objs.error_layer, 32, 72, "Configuration error", fonts.bold_26,
               rgb(248, 251, 253));
    ui_objs.error_body = make_label(ui_objs.error_layer, 32, 120, "", fonts.reg_18,
                                    rgb(220, 231, 235), 576);
    lv_label_set_long_mode(ui_objs.error_body, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_height(ui_objs.error_body, sc(250));
    make_label(ui_objs.error_layer, 32, 398, "Fix launcher.toml and restart.", fonts.reg_16,
               rgb(174, 193, 201));
    make_label(ui_objs.error_layer, 32, 442, "A / B  EXIT", fonts.bold_16, rgb(229, 243, 245));
    lv_obj_add_flag(ui_objs.error_layer, LV_OBJ_FLAG_HIDDEN);

    // Splash screen
    ui_objs.splash_layer = make_gradient(ui_objs.root, 0, 0, screen_width, screen_height,
                                         rgb(43, 64, 73), 255, rgb(7, 13, 20), 255);
    build_brand(ui_objs.splash_brand, ui_objs.splash_layer, 284, 170, 72, custom_logo_splash);
    ui_objs.splash_track =
        make_box(ui_objs.splash_layer, 240, 282, 160, 3, rgb(255, 255, 255), 35, 2);
    ui_objs.splash_fill =
        make_box(ui_objs.splash_layer, 240, 282, 0, 3, rgb(229, 240, 242), 255, 2);
    lv_obj_add_flag(ui_objs.splash_layer, LV_OBJ_FLAG_HIDDEN);

    // Main UI container
    ui_objs.main_layer = lv_obj_create(ui_objs.root);
    init_clean_obj(ui_objs.main_layer, 0, 0, screen_width, screen_height);
    lv_obj_add_flag(ui_objs.main_layer, LV_OBJ_FLAG_HIDDEN);

    // Background tint + vertical gradient
    ui_objs.bg_tint = make_box(ui_objs.main_layer, 0, 0, 640, 440, rgb(12, 25, 35), 190);
    ui_objs.bg_grad = make_gradient(ui_objs.main_layer, 0, 0, 640, 440, rgb(30, 43, 52), 75,
                                    rgb(10, 22, 30), 240);

    // Header
    ui_objs.header_layer = lv_obj_create(ui_objs.main_layer);
    init_clean_obj(ui_objs.header_layer, 0, 0, 640, 64);
    build_brand(ui_objs.header_brand, ui_objs.header_layer, 25, 16, 28, custom_logo_header);
    ui_objs.header_screen = make_label(ui_objs.header_layer, 64, 15, "Vita2Native",
                                       fonts.bold_28, rgb(248, 251, 253), 551);
    lv_obj_set_height(ui_objs.header_screen, lv_font_get_line_height(fonts.bold_28));
    lv_label_set_long_mode(ui_objs.header_screen, LV_LABEL_LONG_MODE_DOTS);

    // Home screen
    ui_objs.home_layer = lv_obj_create(ui_objs.main_layer);
    init_clean_obj(ui_objs.home_layer, 0, 0, 640, 438);
    ui_objs.home_heading =
        make_label(ui_objs.home_layer, 25, 68, "Recent games", fonts.bold_24, rgb(248, 251, 253));

    ui_objs.home_carousel = lv_obj_create(ui_objs.home_layer);
    init_clean_obj(ui_objs.home_carousel, 0, 102, 640, 184);

    ui_objs.home_empty =
        make_box(ui_objs.home_layer, 25, 106, 590, 154, rgb(24, 40, 51), 200, 6);
    lv_obj_set_style_border_color(ui_objs.home_empty, rgb(119, 150, 162), 0);
    lv_obj_set_style_border_opa(ui_objs.home_empty, 75, 0);
    lv_obj_set_style_border_width(ui_objs.home_empty, sc_border(1), 0);
    make_label(ui_objs.home_empty, 24, 40, "No games found", fonts.bold_20, rgb(238, 247, 249));
    lv_obj_t *home_empty_sub = make_label(
        ui_objs.home_empty, 24, 72,
        "Use Web UI on the home screen or place title folders (*/eboot.bin) in your games directory.",
        fonts.reg_16, rgb(164, 188, 196), 542);
    lv_label_set_long_mode(home_empty_sub, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_add_flag(ui_objs.home_empty, LV_OBJ_FLAG_HIDDEN);

    for (int i = 0; i < 3; ++i) {
        static constexpr const char *kIcons[3] = {
            icons::layout_grid,
            icons::download,
            icons::globe,
        };
        static constexpr const char *kTitles[3] = {
            "All games",
            "Downloader",
            "Web UI",
        };
        static constexpr const char *kSubs[3] = {
            "Browse your library",
            "Get & install titles",
            "Manage & import",
        };
        auto &card = ui_objs.action_cards[i];
        const float x = 25 + i * 201;
        card.root = make_box(ui_objs.home_layer, x, 315, 188, 98, rgb(32, 52, 64), 225, 7);
        card.icon_box = make_box(card.root, 14, 15, 34, 34, rgb(204, 230, 234), 24, 6);
        make_centered_label(card.icon_box, kIcons[i], fonts.icon_18, rgb(213, 232, 235));
        card.title = make_label(card.root, 56, 21, kTitles[i], fonts.bold_18, rgb(245, 250, 251), 118);
        card.subtitle =
            make_label(card.root, 14, 60, kSubs[i], fonts.reg_14, rgb(164, 188, 196), 160);
        card.arrow = make_label(card.root, 160, 58, "→", fonts.bold_16, rgb(195, 218, 223), 20);
        card.border = make_box(card.root, 0, 0, 188, 98, rgb(0, 0, 0), LV_OPA_TRANSP, 7);
        lv_obj_set_style_border_width(card.border, sc_border(1), 0);
    }
    lv_obj_add_flag(ui_objs.home_layer, LV_OBJ_FLAG_HIDDEN);

    // All games screen
    ui_objs.all_layer = lv_obj_create(ui_objs.main_layer);
    init_clean_obj(ui_objs.all_layer, 0, 0, 640, 438);
    ui_objs.all_heading =
        make_label(ui_objs.all_layer, 25, 68, "All games", fonts.bold_24, rgb(248, 251, 253));
    ui_objs.all_count =
        make_label(ui_objs.all_layer, 0, 74, "0 GAMES", fonts.bold_14, rgb(174, 192, 200));
    lv_obj_align(ui_objs.all_count, LV_ALIGN_TOP_RIGHT, -sc(25), sc(74));

    ui_objs.all_viewport = lv_obj_create(ui_objs.all_layer);
    init_clean_obj(ui_objs.all_viewport, 0, 98, 640, 340);

    ui_objs.all_empty =
        make_box(ui_objs.all_layer, 25, 108, 590, 154, rgb(24, 40, 51), 200, 6);
    lv_obj_set_style_border_color(ui_objs.all_empty, rgb(119, 150, 162), 0);
    lv_obj_set_style_border_opa(ui_objs.all_empty, 75, 0);
    lv_obj_set_style_border_width(ui_objs.all_empty, sc_border(1), 0);
    make_label(ui_objs.all_empty, 24, 38, "No games in your library yet", fonts.bold_20,
               rgb(238, 247, 249));
    lv_obj_t *all_empty_sub = make_label(
        ui_objs.all_empty, 24, 70,
        "Use Web UI on the home screen or add title folders containing eboot.bin.",
        fonts.reg_16, rgb(164, 188, 196), 542);
    lv_label_set_long_mode(all_empty_sub, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_add_flag(ui_objs.all_empty, LV_OBJ_FLAG_HIDDEN);

    ui_objs.all_scrollbar_track =
        make_box(ui_objs.all_layer, 626, 108, 3, 288, rgb(255, 255, 255), 25, 2);
    ui_objs.all_scrollbar_thumb =
        make_box(ui_objs.all_layer, 626, 108, 3, 80, rgb(225, 237, 239), 180, 2);
    lv_obj_add_flag(ui_objs.all_scrollbar_track, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(ui_objs.all_scrollbar_thumb, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(ui_objs.all_layer, LV_OBJ_FLAG_HIDDEN);

    // Web UI screen
    ui_objs.web_layer = lv_obj_create(ui_objs.main_layer);
    init_clean_obj(ui_objs.web_layer, 0, 0, 640, 438);
    ui_objs.web_subtitle =
        make_label(ui_objs.web_layer, 25, 68,
                   "Manage your library, metadata, and package imports from a browser.",
                   fonts.reg_16, rgb(174, 193, 201));

    {
        auto &card = ui_objs.web_card;
        card.root = make_box(ui_objs.web_layer, 25, 112, 590, 118, rgb(24, 40, 51), 225, 7);
        card.icon_box = make_box(card.root, 18, 22, 40, 40, rgb(255, 255, 255), 22, 6);
        card.icon_label = make_centered_label(card.icon_box, icons::globe, fonts.icon_18,
                                              rgb(226, 238, 240));
        card.title = make_label(card.root, 72, 20, "Web management interface", fonts.bold_20,
                                rgb(244, 249, 251), 420);
        card.subtitle = make_label(card.root, 72, 48,
                                   "Import .pkg titles, edit metadata & assets, or delete games",
                                   fonts.reg_14, rgb(164, 188, 196), 440);
        card.url = make_label(card.root, 18, 82, "", fonts.bold_16, rgb(94, 234, 212), 554);
        lv_obj_set_height(card.url, lv_font_get_line_height(fonts.bold_16));
        lv_label_set_long_mode(card.url, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_add_flag(card.url, LV_OBJ_FLAG_HIDDEN);
        card.badge = make_box(card.root, 524, 22, 48, 24, rgb(255, 255, 255), 24, 12);
        card.badge_label =
            make_centered_label(card.badge, "OFF", fonts.bold_14, rgb(199, 218, 224));
        card.border = make_box(card.root, 0, 0, 590, 118, rgb(0, 0, 0), LV_OPA_TRANSP, 7);
        lv_obj_set_style_border_width(card.border, sc_border(2), 0);
        lv_obj_set_style_border_color(card.border, rgb(241, 248, 250), 0);
    }
    lv_obj_add_flag(ui_objs.web_layer, LV_OBJ_FLAG_HIDDEN);

    // Downloader screen
    ui_objs.dl_layer = lv_obj_create(ui_objs.main_layer);
    init_clean_obj(ui_objs.dl_layer, 0, 0, 640, 438);

    ui_objs.dl_search_box = make_box(ui_objs.dl_layer, 25, 66, 346, 36, rgb(18, 32, 42), 235, 6);
    make_label(ui_objs.dl_search_box, 12, 9, icons::search, fonts.icon_18, rgb(164, 188, 196));
    ui_objs.dl_search_label = make_label(ui_objs.dl_search_box, 36, 9, "Search titles...",
                                         fonts.reg_16, rgb(150, 174, 184), 246);
    lv_obj_set_height(ui_objs.dl_search_label, lv_font_get_line_height(fonts.reg_16));
    lv_label_set_long_mode(ui_objs.dl_search_label, LV_LABEL_LONG_MODE_DOTS);
    ui_objs.dl_search_count =
        make_label(ui_objs.dl_search_box, 0, 10, "", fonts.bold_14, rgb(154, 179, 189));
    lv_obj_align(ui_objs.dl_search_count, LV_ALIGN_RIGHT_MID, -sc(10), 0);
    ui_objs.dl_search_border =
        make_box(ui_objs.dl_search_box, 0, 0, 346, 36, rgb(0, 0, 0), LV_OPA_TRANSP, 6);
    lv_obj_set_style_border_width(ui_objs.dl_search_border, sc_border(1), 0);

    ui_objs.dl_region_btn = make_box(ui_objs.dl_layer, 381, 66, 116, 36, rgb(24, 40, 51), 235, 6);
    ui_objs.dl_region_label =
        make_centered_label(ui_objs.dl_region_btn, "Region: ALL", fonts.bold_14,
                            rgb(225, 237, 239));
    ui_objs.dl_region_border =
        make_box(ui_objs.dl_region_btn, 0, 0, 116, 36, rgb(0, 0, 0), LV_OPA_TRANSP, 6);
    lv_obj_set_style_border_width(ui_objs.dl_region_border, sc_border(1), 0);

    ui_objs.dl_refresh_btn = make_box(ui_objs.dl_layer, 507, 66, 108, 36, rgb(24, 40, 51), 235, 6);
    make_label(ui_objs.dl_refresh_btn, 22, 9, icons::refresh_cw, fonts.icon_18,
               rgb(213, 232, 235));
    ui_objs.dl_refresh_label =
        make_label(ui_objs.dl_refresh_btn, 48, 10, "Sync", fonts.bold_14, rgb(225, 237, 239));
    ui_objs.dl_refresh_border =
        make_box(ui_objs.dl_refresh_btn, 0, 0, 108, 36, rgb(0, 0, 0), LV_OPA_TRANSP, 6);
    lv_obj_set_style_border_width(ui_objs.dl_refresh_border, sc_border(1), 0);

    for (int i = 0; i < 5; ++i) {
        auto &row = ui_objs.dl_rows[i];
        row.root = make_box(ui_objs.dl_layer, 25, 112.0f + i * 62.0f, 590, 56, rgb(24, 40, 51),
                            225, 6);
        row.title = make_label(row.root, 14, 7, "", fonts.bold_16, rgb(245, 250, 251), 446);
        lv_obj_set_height(row.title, lv_font_get_line_height(fonts.bold_16));
        lv_label_set_long_mode(row.title, LV_LABEL_LONG_MODE_DOTS);
        row.meta = make_meta_pairs(row.root, 14, 30, 446, fonts.reg_14, rgb(122, 168, 182),
                                   rgb(154, 179, 189));
        row.badge = make_box(row.root, 0, 16, 0, 24, rgb(40, 62, 74), 255, 12);
        lv_obj_set_width(row.badge, LV_SIZE_CONTENT);
        lv_obj_set_style_pad_hor(row.badge, sc(12), 0);
        row.badge_label =
            make_centered_label(row.badge, "GET", fonts.bold_14, rgb(225, 237, 239));
        lv_obj_align(row.badge, LV_ALIGN_RIGHT_MID, -sc(14), 0);
        row.border = make_box(row.root, 0, 0, 590, 56, rgb(0, 0, 0), LV_OPA_TRANSP, 6);
        lv_obj_set_style_border_width(row.border, sc_border(1), 0);
        lv_obj_add_flag(row.root, LV_OBJ_FLAG_HIDDEN);
    }

    ui_objs.dl_empty_box = make_box(ui_objs.dl_layer, 25, 112, 590, 150, rgb(24, 40, 51), 200, 6);
    lv_obj_set_style_border_color(ui_objs.dl_empty_box, rgb(119, 150, 162), 0);
    lv_obj_set_style_border_opa(ui_objs.dl_empty_box, 75, 0);
    lv_obj_set_style_border_width(ui_objs.dl_empty_box, sc_border(1), 0);
    ui_objs.dl_empty_title =
        make_label(ui_objs.dl_empty_box, 24, 36, "", fonts.bold_20, rgb(238, 247, 249), 542);
    ui_objs.dl_empty_sub =
        make_label(ui_objs.dl_empty_box, 24, 70, "", fonts.reg_16, rgb(164, 188, 196), 542);
    lv_label_set_long_mode(ui_objs.dl_empty_sub, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_add_flag(ui_objs.dl_empty_box, LV_OBJ_FLAG_HIDDEN);

    ui_objs.dl_scrollbar_track =
        make_box(ui_objs.dl_layer, 626, 112, 3, 304, rgb(255, 255, 255), 25, 2);
    ui_objs.dl_scrollbar_thumb =
        make_box(ui_objs.dl_layer, 626, 112, 3, 80, rgb(225, 237, 239), 180, 2);
    lv_obj_add_flag(ui_objs.dl_scrollbar_track, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(ui_objs.dl_scrollbar_thumb, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(ui_objs.dl_layer, LV_OBJ_FLAG_HIDDEN);

    // Game Info screen
    ui_objs.info_layer = lv_obj_create(ui_objs.main_layer);
    init_clean_obj(ui_objs.info_layer, 0, 0, 640, 438);

    ui_objs.info_icon_card =
        make_gradient(ui_objs.info_layer, info_icon_slot_x, info_icon_slot_y, info_icon_slot_w,
                      info_icon_slot_h, rgb(32, 54, 68), 255, rgb(14, 26, 36), 255);
    lv_obj_set_style_radius(ui_objs.info_icon_card, sc(6), 0);
    lv_obj_set_style_clip_corner(ui_objs.info_icon_card, true, 0);
    ui_objs.info_icon_img = lv_image_create(ui_objs.info_icon_card);
    init_clean_obj(ui_objs.info_icon_img, 0, 0, info_icon_slot_w, info_icon_slot_h);
    ui_objs.info_icon_fallback =
        make_label(ui_objs.info_icon_card, 0, 0, "", fonts.bold_20, rgb(159, 190, 201));
    lv_obj_set_style_text_opa(ui_objs.info_icon_fallback, 140, 0);
    lv_obj_align(ui_objs.info_icon_fallback, LV_ALIGN_CENTER, 0, 0);
    ui_objs.info_icon_border =
        make_box(ui_objs.info_icon_card, 0, 0, info_icon_slot_w, info_icon_slot_h,
                 rgb(0, 0, 0), LV_OPA_TRANSP, 6);
    lv_obj_set_style_border_color(ui_objs.info_icon_border, rgb(255, 255, 255), 0);
    lv_obj_set_style_border_opa(ui_objs.info_icon_border, 70, 0);
    lv_obj_set_style_border_width(ui_objs.info_icon_border, sc_border(1), 0);

    ui_objs.info_badges = lv_obj_create(ui_objs.info_layer);
    init_clean_obj(ui_objs.info_badges, 162, 70, 453, 28);
    lv_obj_set_flex_flow(ui_objs.info_badges, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(ui_objs.info_badges, sc(8), 0);

    auto make_badge = [&](lv_obj_t *&pill, lv_obj_t *&lbl, lv_color_t bg, lv_opa_t bg_opa,
                          lv_color_t fg) {
        pill = make_box(ui_objs.info_badges, 0, 0, 0, 26, bg, bg_opa, 13);
        lv_obj_set_width(pill, LV_SIZE_CONTENT);
        lv_obj_set_style_pad_hor(pill, sc(11), 0);
        lbl = make_centered_label(pill, "", fonts.bold_14, fg);
    };
    make_badge(ui_objs.info_badge_id, ui_objs.info_badge_id_label, rgb(135, 174, 185), 35,
               rgb(229, 243, 245));
    make_badge(ui_objs.info_badge_cat, ui_objs.info_badge_cat_label, rgb(255, 255, 255), 18,
               rgb(199, 218, 224));
    make_badge(ui_objs.info_badge_rating, ui_objs.info_badge_rating_label, rgb(255, 255, 255), 18,
               rgb(245, 215, 130));

    ui_objs.info_desc = make_label(ui_objs.info_layer, info_desc_x, info_desc_y, "",
                                   fonts.reg_16, rgb(184, 203, 211), info_desc_w);
    lv_obj_set_height(ui_objs.info_desc, sc(info_desc_max_h));
    lv_label_set_long_mode(ui_objs.info_desc, LV_LABEL_LONG_MODE_DOTS);

    ui_objs.info_play_btn =
        make_box(ui_objs.info_layer, info_desc_x, 186, info_btn_w, info_btn_h,
                 rgb(225, 237, 239), 255, 5);
    lv_obj_set_style_border_color(ui_objs.info_play_btn, rgb(248, 252, 255), 0);
    lv_obj_set_style_border_opa(ui_objs.info_play_btn, 0, 0);
    lv_obj_set_style_border_width(ui_objs.info_play_btn, sc_border(1), 0);
    ui_objs.info_play_label =
        make_centered_label(ui_objs.info_play_btn, "PLAY", fonts.bold_16, rgb(14, 28, 35));

    ui_objs.info_settings_btn =
        make_box(ui_objs.info_layer, info_desc_x + info_btn_w + info_btn_gap_x, 186, info_btn_w,
                 info_btn_h, rgb(40, 62, 74), 255, 5);
    lv_obj_set_style_border_color(ui_objs.info_settings_btn, rgb(140, 173, 184), 0);
    lv_obj_set_style_border_opa(ui_objs.info_settings_btn, 90, 0);
    lv_obj_set_style_border_width(ui_objs.info_settings_btn, sc_border(1), 0);
    ui_objs.info_settings_label = make_centered_label(ui_objs.info_settings_btn, "GAME SETTINGS",
                                                      fonts.bold_16, rgb(225, 236, 239));

    ui_objs.info_shot_heading =
        make_label(ui_objs.info_layer, 25, 238, "Gallery", fonts.bold_20, rgb(248, 251, 253));
    ui_objs.info_shot_count =
        make_label(ui_objs.info_layer, 0, 242, "", fonts.bold_14, rgb(174, 192, 200));
    lv_obj_align(ui_objs.info_shot_count, LV_ALIGN_TOP_RIGHT, -sc(25), sc(242));

    ui_objs.info_shot_empty =
        make_box(ui_objs.info_layer, 25, 268, 590, 148, rgb(24, 40, 51), 150, 6);
    lv_obj_set_style_border_color(ui_objs.info_shot_empty, rgb(119, 150, 162), 0);
    lv_obj_set_style_border_opa(ui_objs.info_shot_empty, 60, 0);
    lv_obj_set_style_border_width(ui_objs.info_shot_empty, sc_border(1), 0);
    make_centered_label(ui_objs.info_shot_empty, "No media available.", fonts.reg_16,
                        rgb(155, 179, 188));
    lv_obj_add_flag(ui_objs.info_shot_empty, LV_OBJ_FLAG_HIDDEN);

    ui_objs.info_shot_strip = lv_obj_create(ui_objs.info_layer);
    init_clean_obj(ui_objs.info_shot_strip, 25, 268, 590, 152);
    lv_obj_add_flag(ui_objs.info_layer, LV_OBJ_FLAG_HIDDEN);

    // Game Settings screen
    ui_objs.settings_layer = lv_obj_create(ui_objs.main_layer);
    init_clean_obj(ui_objs.settings_layer, 0, 0, 640, 438);
    ui_objs.settings_subtitle =
        make_label(ui_objs.settings_layer, 25, 68, "", fonts.reg_16, rgb(174, 193, 201), 485);
    lv_obj_set_height(ui_objs.settings_subtitle, lv_font_get_line_height(fonts.reg_16));
    lv_label_set_long_mode(ui_objs.settings_subtitle, LV_LABEL_LONG_MODE_DOTS);

    ui_objs.settings_file_badge =
        make_box(ui_objs.settings_layer, 0, 66, 0, 26, rgb(135, 174, 185), 35, 13);
    lv_obj_set_width(ui_objs.settings_file_badge, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_hor(ui_objs.settings_file_badge, sc(11), 0);
    ui_objs.settings_file_label =
        make_centered_label(ui_objs.settings_file_badge, "v2n.toml", fonts.bold_14,
                            rgb(229, 243, 245));
    lv_obj_align(ui_objs.settings_file_badge, LV_ALIGN_TOP_RIGHT, -sc(25), sc(66));

    {
        static constexpr const char *kTitles[State::game_setting_count] = {
            "Auto frame skip",
            "Auto render scaling",
            "MSAA",
            "Stats overlay",
        };
        static constexpr const char *kSubtitles[State::game_setting_count] = {
            "Skip rendering frames when below 60 Hz to keep game speed",
            "Render scenes at display resolution before upscaling",
            "Multisampling: Auto follows the GPU, On and Off force it",
            "Show performance statistics while playing",
        };
        for (int i = 0; i < State::game_setting_count; ++i) {
            auto &row = ui_objs.settings_rows[i];
            const float y = settings_row_top + i * settings_row_step;
            row.root = make_box(ui_objs.settings_layer, 25, y, 590, settings_row_height,
                                rgb(24, 40, 51), 225, 7);
            row.title = make_label(row.root, 20, 8, kTitles[i], fonts.bold_20,
                                   rgb(245, 250, 251), 460);
            row.subtitle = make_label(row.root, 20, 36, kSubtitles[i], fonts.reg_14,
                                      rgb(164, 188, 196), 470);
            if (i == 2) {
                row.mode_pill =
                    make_box(row.root, 470, 18, 100, 30, rgb(42, 66, 80), 255, 15);
                row.mode_label = make_centered_label(row.mode_pill, "Auto", fonts.bold_14,
                                                     rgb(225, 237, 239));
            } else {
                row.switch_track =
                    make_box(row.root, 514, 18, 56, 30, rgb(42, 66, 80), 255, 15);
                row.switch_thumb =
                    make_box(row.switch_track, 4, 4, 22, 22, rgb(199, 218, 224), 255, 11);
            }
            row.border = make_box(row.root, 0, 0, 590, settings_row_height, rgb(0, 0, 0),
                                  LV_OPA_TRANSP, 7);
            lv_obj_set_style_border_width(row.border, sc_border(1), 0);
        }
    }
    ui_objs.settings_note =
        make_label(ui_objs.settings_layer, 25, settings_note_top,
                   "Stored per game in v2n.toml and passed to vita2native on launch.",
                   fonts.reg_14, rgb(140, 165, 176), 590);
    lv_obj_add_flag(ui_objs.settings_layer, LV_OBJ_FLAG_HIDDEN);

    // Footer
    ui_objs.footer_layer = make_box(ui_objs.main_layer, 0, 438, 640, 42, rgb(12, 26, 35), 250);
    make_box(ui_objs.footer_layer, 0, 0, 640, 1, rgb(159, 190, 201), 40);

    lv_obj_t *dpad = lv_image_create(ui_objs.footer_layer);
    init_clean_obj(dpad, 24, 10, 22, 22);
    lv_image_set_src(dpad, &icon_dpad.dsc);
    make_label(ui_objs.footer_layer, 54, 13, "NAVIGATE", fonts.bold_14, rgb(191, 210, 217));

    ui_objs.footer_select_icon = lv_image_create(ui_objs.footer_layer);
    init_clean_obj(ui_objs.footer_select_icon, 0, 10, 22, 22);
    lv_image_set_src(ui_objs.footer_select_icon, &icon_key_a.dsc);
    ui_objs.footer_select_label =
        make_label(ui_objs.footer_layer, 0, 13, "SELECT", fonts.bold_14, rgb(191, 210, 217));

    ui_objs.footer_back_icon = lv_image_create(ui_objs.footer_layer);
    init_clean_obj(ui_objs.footer_back_icon, 0, 10, 22, 22);
    lv_image_set_src(ui_objs.footer_back_icon, &icon_key_b.dsc);
    ui_objs.footer_back_label =
        make_label(ui_objs.footer_layer, 0, 13, "EXIT", fonts.bold_14, rgb(191, 210, 217));

    create_toast(ui_objs.toast, ui_objs.main_layer);
    create_confirm_modal(ui_objs.confirm_modal, ui_objs.main_layer);

    // On-screen keyboard modal for Downloader search
    {
        auto &osk = ui_objs.dl_osk;
        osk.backdrop = make_box(ui_objs.main_layer, 0, 0, screen_width, screen_height,
                                rgb(6, 13, 19), 195);
        osk.card = make_box(osk.backdrop, 40, 96, 560, 276, rgb(20, 35, 45), 252, 8);
        lv_obj_set_style_border_color(osk.card, rgb(195, 222, 230), 0);
        lv_obj_set_style_border_opa(osk.card, 110, 0);
        lv_obj_set_style_border_width(osk.card, sc_border(1), 0);

        osk.input_box = make_box(osk.card, 22, 16, 516, 36, rgb(10, 19, 27), 255, 6);
        lv_obj_set_style_border_color(osk.input_box, rgb(106, 198, 222), 0);
        lv_obj_set_style_border_opa(osk.input_box, 180, 0);
        lv_obj_set_style_border_width(osk.input_box, sc_border(1), 0);
        osk.input_label =
            make_label(osk.input_box, 12, 9, "_", fonts.reg_16, rgb(245, 250, 251), 492);

        static constexpr const char *kKeyCaps[4][10] = {
            { "1", "2", "3", "4", "5", "6", "7", "8", "9", "0" },
            { "Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P" },
            { "A", "S", "D", "F", "G", "H", "J", "K", "L", "-" },
            { "Z", "X", "C", "V", "B", "N", "M", ".", ":", "_" },
        };
        for (int r = 0; r < 4; ++r) {
            for (int c = 0; c < 10; ++c) {
                auto &kw = osk.char_keys[r][c];
                kw.box = make_box(osk.card, 22.0f + c * 52.0f, 64.0f + r * 38.0f, 46, 32,
                                  rgb(34, 54, 67), 255, 5);
                kw.label = make_centered_label(kw.box, kKeyCaps[r][c], fonts.bold_16,
                                               rgb(225, 237, 239));
            }
        }
        static constexpr float kActX[4] = { 22.0f, 204.0f, 306.0f, 424.0f };
        static constexpr float kActW[4] = { 176.0f, 96.0f, 112.0f, 114.0f };
        static constexpr const char *kActText[4] = { "SPACE", "DEL", "CLEAR", "DONE" };
        static constexpr const char *kActHint[4] = { nullptr, nullptr, "SEL", "START" };
        for (int c = 0; c < 4; ++c) {
            auto &kw = osk.action_keys[c];
            kw.box = make_box(osk.card, kActX[c], 220, kActW[c], 36, rgb(34, 54, 67), 255, 5);
            if (!kActHint[c]) {
                kw.label =
                    make_centered_label(kw.box, kActText[c], fonts.bold_14, rgb(225, 237, 239));
            } else {
                lv_obj_set_flex_flow(kw.box, LV_FLEX_FLOW_ROW);
                lv_obj_set_flex_align(kw.box, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                                      LV_FLEX_ALIGN_CENTER);
                lv_obj_set_style_pad_column(kw.box, sc(6), 0);

                kw.hint_box = make_box(kw.box, 0, 0, 0, 18, rgb(20, 35, 45), 255, 4);
                lv_obj_set_width(kw.hint_box, LV_SIZE_CONTENT);
                lv_obj_set_style_pad_hor(kw.hint_box, sc(5), 0);
                lv_obj_set_style_border_color(kw.hint_box, rgb(135, 174, 185), 0);
                lv_obj_set_style_border_opa(kw.hint_box, 120, 0);
                lv_obj_set_style_border_width(kw.hint_box, sc_border(1), 0);
                kw.hint_label =
                    make_centered_label(kw.hint_box, kActHint[c], fonts.bold_12, rgb(174, 198, 208));

                kw.label = make_label(kw.box, 0, 0, kActText[c], fonts.bold_14, rgb(225, 237, 239));
            }
        }
        lv_obj_add_flag(osk.backdrop, LV_OBJ_FLAG_HIDDEN);
    }

    // Download confirm / progress modal
    {
        auto &m = ui_objs.dl_modal;
        m.backdrop = make_box(ui_objs.main_layer, 0, 0, screen_width, screen_height,
                              rgb(6, 13, 19), 195);
        m.card = make_box(m.backdrop, 100, 132, 440, 204, rgb(20, 35, 45), 252, 8);
        lv_obj_set_style_border_color(m.card, rgb(195, 222, 230), 0);
        lv_obj_set_style_border_opa(m.card, 110, 0);
        lv_obj_set_style_border_width(m.card, sc_border(1), 0);

        m.title = make_label(m.card, 24, 20, "", fonts.bold_20, rgb(248, 251, 253), 392);
        lv_obj_set_height(m.title, lv_font_get_line_height(fonts.bold_20));
        lv_label_set_long_mode(m.title, LV_LABEL_LONG_MODE_DOTS);
        m.meta = make_meta_pairs(m.card, 24, 48, 392, fonts.bold_14, rgb(94, 234, 212),
                                 rgb(94, 234, 212));
        m.body = make_label(m.card, 24, 78, "", fonts.reg_16, rgb(174, 193, 201), 392);
        lv_label_set_long_mode(m.body, LV_LABEL_LONG_MODE_WRAP);

        m.bar_track = make_box(m.card, 24, 114, 392, 10, rgb(255, 255, 255), 28, 5);
        m.bar_fill = make_box(m.bar_track, 0, 0, 0, 10, rgb(45, 212, 191), 255, 5);

        m.confirm_icon = lv_image_create(m.card);
        init_clean_obj(m.confirm_icon, 0, 154, 22, 22);
        lv_image_set_src(m.confirm_icon, &icon_key_a.dsc);
        m.confirm_label = make_label(m.card, 0, 156, "INSTALL", fonts.bold_16, rgb(225, 237, 240));

        m.cancel_icon = lv_image_create(m.card);
        init_clean_obj(m.cancel_icon, 0, 154, 22, 22);
        lv_image_set_src(m.cancel_icon, &icon_key_b.dsc);
        m.cancel_label = make_label(m.card, 0, 156, "CANCEL", fonts.bold_16, rgb(225, 237, 240));

        lv_obj_add_flag(m.backdrop, LV_OBJ_FLAG_HIDDEN);
    }
}

void set_visible(lv_obj_t *obj, bool show)
{
    if (show)
        lv_obj_clear_flag(obj, LV_OBJ_FLAG_HIDDEN);
    else
        lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
}

void set_opa_if_changed(lv_obj_t *obj, lv_opa_t opa)
{
    if (lv_obj_get_style_opa(obj, LV_PART_MAIN) != opa)
        lv_obj_set_style_opa(obj, opa, 0);
}

void set_pos_if_changed(lv_obj_t *obj, int32_t x, int32_t y)
{
    if (lv_obj_get_style_x(obj, LV_PART_MAIN) != x || lv_obj_get_style_y(obj, LV_PART_MAIN) != y)
        lv_obj_set_pos(obj, x, y);
}

void rebuild_game_lists(const State &a)
{
    ui_objs.recent_cards.clear();
    lv_obj_clean(ui_objs.home_carousel);

    const int rc = a.recent_count();
    for (int i = 0; i < rc; ++i) {
        ui_objs.recent_cards.push_back(build_game_card(
            ui_objs.home_carousel, 25 + i * 320, 4, 310, 176, a.games[i], fonts.bold_22, 16,
            176 - 36, 310 - 32, 220));
    }
    set_visible(ui_objs.home_carousel, rc > 0);
    set_visible(ui_objs.home_empty, rc == 0);

    ui_objs.all_cards.clear();
    lv_obj_clean(ui_objs.all_viewport);

    const int total = static_cast<int>(a.games.size());
    for (int i = 0; i < total; ++i) {
        ui_objs.all_cards.push_back(build_game_card(
            ui_objs.all_viewport, 25 + (i % 2) * 301, 2 + (i / 2) * 170, 289, 164, a.games[i],
            fonts.bold_20, 14, 129, 260, 225));
    }
    set_visible(ui_objs.all_viewport, total > 0);
    set_visible(ui_objs.all_empty, total == 0);
    const std::string count_text =
        std::to_string(total) + (total == 1 ? " GAME" : " GAMES");
    lv_label_set_text(ui_objs.all_count, count_text.c_str());
    lv_obj_align(ui_objs.all_count, LV_ALIGN_TOP_RIGHT, -sc(25), sc(74));

    all_scroll_row = 0;
    last_all_focus = -1;
    last_info_game = -1;
    last_settings_game = -1;
    last_games_revision = a.games_revision;
}

void update_header_and_footer(const State &a)
{
    std::string name = "Vita2Native";
    if (a.screen == Screen::AllGames)
        name = "All Games";
    else if (a.screen == Screen::Downloader)
        name = "Downloader";
    else if (a.screen == Screen::WebUI)
        name = "Web UI";
    else if (a.screen == Screen::GameSettings)
        name = "Game Settings";
    else if (a.screen == Screen::GameInfo) {
        if (a.info_game >= 0 && a.info_game < static_cast<int>(a.games.size()))
            name = a.games[a.info_game].name;
        else
            name = "Game Info";
    }
    if (last_header_text != name || last_mode == ViewMode::None) {
        lv_label_set_text(ui_objs.header_screen, name.c_str());
        last_header_text = std::move(name);
    }

    const char *select = "SELECT";
    if (a.screen == Screen::GameSettings)
        select = "TOGGLE";
    else if (a.screen == Screen::Downloader && a.dl_osk_open)
        select = "KEY";
    else if (a.screen == Screen::Downloader &&
             (a.dl_modal == DownloadModal::Confirm || a.dl_focus == DownloadFocus::List))
        select = "INSTALL";

    const char *back = a.screen != Screen::Home ? "BACK" : "EXIT";
    if (a.screen == Screen::Downloader && a.dl_modal != DownloadModal::None)
        back = "CANCEL";
    if (last_footer_back != back || last_footer_select != select) {
        lv_point_t back_sz{}, select_sz{};
        lv_text_get_size(&back_sz, back, fonts.bold_14, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        lv_text_get_size(&select_sz, select, fonts.bold_14, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        const int32_t back_cx = sc(615) - back_sz.x - sc(19);
        const int32_t select_cx = back_cx - sc(11) - sc(22) - select_sz.x - sc(19);

        lv_obj_set_pos(ui_objs.footer_select_icon, select_cx - sc(11), sc(10));
        lv_obj_set_pos(ui_objs.footer_select_label, select_cx + sc(19), sc(13));
        lv_label_set_text(ui_objs.footer_select_label, select);
        lv_obj_set_pos(ui_objs.footer_back_icon, back_cx - sc(11), sc(10));
        lv_obj_set_pos(ui_objs.footer_back_label, back_cx + sc(19), sc(13));
        lv_label_set_text(ui_objs.footer_back_label, back);
        last_footer_select = select;
        last_footer_back = back;
    }
}

void sync_home(const State &a, Uint32 now)
{
    const float heading = entrance(a, now);
    set_opa_if_changed(ui_objs.home_heading, opa_from_float(heading));
    set_pos_if_changed(ui_objs.home_heading, sc(25), sc(68.0f + 8.0f * (1.0f - heading)));

    const int rc = static_cast<int>(ui_objs.recent_cards.size());
    if (rc == 0) {
        const float entry = entrance(a, now, 65);
        set_pos_if_changed(ui_objs.home_empty, sc(25), sc(106.0f + 12.0f * (1.0f - entry)));
        set_opa_if_changed(ui_objs.home_empty, opa_from_float(entry));
    } else {
        const float current_offset = a.motion_offset(now);
        constexpr float pitch = 320.0f;
        const bool recent_focused = (a.home_focus == HomeFocus::RecentGames);
        const int center_rel = static_cast<int>(std::lround(-current_offset));

        for (int id = 0; id < rc; ++id) {
            int rel = 0;
            if (rc == 2) {
                rel = (id == a.selected) ? 0 : (current_offset >= 0.0f ? -1 : 1);
            } else {
                int d = ((id - a.selected - center_rel) % rc + rc) % rc;
                if (d > rc / 2)
                    d -= rc;
                rel = center_rel + d;
            }
            const float slot = static_cast<float>(rel) + current_offset;
            const float active = (id == a.selected) ? 1.0f : 0.0f;
            const float entry = entrance(a, now, 65 + std::max(0, rel) * 50);
            auto &card = ui_objs.recent_cards[id];
            set_pos_if_changed(card.root, sc(25.0f + slot * pitch),
                               sc(4.0f + 12.0f * (1.0f - entry)));
            set_opa_if_changed(card.root, opa_from_float(entry));

            const lv_color_t edge_c = recent_focused ? rgb(248, 252, 255) : rgb(255, 255, 255);
            const lv_opa_t edge_opa = static_cast<lv_opa_t>(
                recent_focused ? std::lround(55.0f + 200.0f * active)
                               : std::lround(45.0f + 55.0f * active));
            const int32_t edge_w = sc_border(1.0f + active);
            if (lv_obj_get_style_border_opa(card.border, LV_PART_MAIN) != edge_opa ||
                lv_obj_get_style_border_width(card.border, LV_PART_MAIN) != edge_w ||
                lv_color_to_u32(lv_obj_get_style_border_color(card.border, LV_PART_MAIN)) !=
                    lv_color_to_u32(edge_c)) {
                lv_obj_set_style_border_color(card.border, edge_c, 0);
                lv_obj_set_style_border_opa(card.border, edge_opa, 0);
                lv_obj_set_style_border_width(card.border, edge_w, 0);
            }
        }
    }

    const float fp =
        a.focus_start ? ease_out(static_cast<float>(now - a.focus_start) / static_cast<float>(focus_duration))
                      : 1.0f;
    for (int i = 0; i < 3; ++i) {
        static constexpr HomeFocus kTargets[3] = {
            HomeFocus::AllGames,
            HomeFocus::Downloader,
            HomeFocus::WebUI,
        };
        const float show = entrance(a, now, 240 + i * 65);
        const HomeFocus target = kTargets[i];
        const float focused =
            (a.home_focus == target ? fp : 0.0f) + (a.previous_home_focus == target ? 1.0f - fp : 0.0f);
        auto &card = ui_objs.action_cards[i];
        set_pos_if_changed(card.root, sc(25 + i * 201), sc(315.0f + 12.0f * (1.0f - show)));
        set_opa_if_changed(card.root, opa_from_float(show));
        const lv_color_t border_c = rgb(187 + static_cast<int>(52 * focused),
                                        211 + static_cast<int>(37 * focused),
                                        219 + static_cast<int>(30 * focused));
        const lv_opa_t border_opa = static_cast<lv_opa_t>(60 + static_cast<int>(195 * focused));
        const int32_t border_w = sc_border(1.0f + focused);
        if (lv_obj_get_style_border_opa(card.border, LV_PART_MAIN) != border_opa ||
            lv_obj_get_style_border_width(card.border, LV_PART_MAIN) != border_w ||
            lv_color_to_u32(lv_obj_get_style_border_color(card.border, LV_PART_MAIN)) !=
                lv_color_to_u32(border_c)) {
            lv_obj_set_style_border_color(card.border, border_c, 0);
            lv_obj_set_style_border_opa(card.border, border_opa, 0);
            lv_obj_set_style_border_width(card.border, border_w, 0);
        }
    }
}

void sync_all_games(const State &a, Uint32 now)
{
    const float heading = entrance(a, now);
    const float head_off = 8.0f * (1.0f - heading);
    set_opa_if_changed(ui_objs.all_heading, opa_from_float(heading));
    set_pos_if_changed(ui_objs.all_heading, sc(25), sc(68.0f + head_off));
    set_opa_if_changed(ui_objs.all_count, opa_from_float(heading));
    lv_obj_align(ui_objs.all_count, LV_ALIGN_TOP_RIGHT, -sc(25), sc(74.0f + head_off));

    const int count = static_cast<int>(ui_objs.all_cards.size());
    if (count == 0) {
        const float show = entrance(a, now, 60);
        set_pos_if_changed(ui_objs.all_empty, sc(25), sc(108.0f + 10.0f * (1.0f - show)));
        set_opa_if_changed(ui_objs.all_empty, opa_from_float(show));
        set_visible(ui_objs.all_scrollbar_track, false);
        set_visible(ui_objs.all_scrollbar_thumb, false);
    } else {
        const int focus_row = a.all_focus / 2;
        if (focus_row < all_scroll_row)
            all_scroll_row = focus_row;
        if (focus_row >= all_scroll_row + 2)
            all_scroll_row = focus_row - 1;
        const int total_rows = (count + 1) / 2;
        all_scroll_row = std::clamp(all_scroll_row, 0, std::max(0, total_rows - 2));

        const float scroll_y = static_cast<float>(all_scroll_row * 170);
        for (int i = 0; i < count; ++i) {
            const int row = i / 2;
            const int vis_idx = std::max(0, (row - all_scroll_row) * 2 + (i % 2));
            const float show = entrance(a, now, 60 + std::min(vis_idx, 3) * 60);
            const float x = 25 + (i % 2) * 301;
            const float y = 2 + row * 170 - scroll_y + 10.0f * (1.0f - show);
            auto &card = ui_objs.all_cards[i];
            set_pos_if_changed(card.root, sc(x), sc(y));
            set_opa_if_changed(card.root, opa_from_float(show));
            if (last_all_focus != a.all_focus || last_mode != ViewMode::AllGames) {
                const bool focused = (a.all_focus == i);
                lv_obj_set_style_border_color(
                    card.border, focused ? rgb(248, 252, 255) : rgb(255, 255, 255), 0);
                lv_obj_set_style_border_opa(card.border, focused ? 255 : 60, 0);
                lv_obj_set_style_border_width(card.border, sc_border(focused ? 2 : 1), 0);
            }
        }

        const bool need_scroll = total_rows > 2;
        set_visible(ui_objs.all_scrollbar_track, need_scroll);
        set_visible(ui_objs.all_scrollbar_thumb, need_scroll);
        if (need_scroll) {
            constexpr float track_h = 288.0f;
            const float thumb_h = std::max(36.0f, track_h * 2.0f / total_rows);
            const float max_scroll = static_cast<float>(total_rows - 2);
            const float thumb_y = 108.0f + (track_h - thumb_h) * (all_scroll_row / max_scroll);
            lv_obj_set_height(ui_objs.all_scrollbar_thumb, sc(thumb_h));
            set_pos_if_changed(ui_objs.all_scrollbar_thumb, sc(626), sc(thumb_y));
        }
    }
    last_all_focus = a.all_focus;
}

void sync_downloader(const State &a, Uint32 now)
{
    const float bar_ent = entrance(a, now);
    const float bar_off = 8.0f * (1.0f - bar_ent);
    set_opa_if_changed(ui_objs.dl_search_box, opa_from_float(bar_ent));
    set_pos_if_changed(ui_objs.dl_search_box, sc(25), sc(66.0f + bar_off));
    set_opa_if_changed(ui_objs.dl_region_btn, opa_from_float(bar_ent));
    set_pos_if_changed(ui_objs.dl_region_btn, sc(381), sc(66.0f + bar_off));
    set_opa_if_changed(ui_objs.dl_refresh_btn, opa_from_float(bar_ent));
    set_pos_if_changed(ui_objs.dl_refresh_btn, sc(507), sc(66.0f + bar_off));

    const bool entered = (last_mode != ViewMode::Downloader);
    const bool list_dirty =
        entered || last_dl_revision != a.catalog_revision ||
        last_dl_filter_rev != a.catalog_filter_revision || last_dl_games_rev != a.games_revision ||
        last_dl_selected != a.dl_selected || last_dl_focus != a.dl_focus ||
        last_dl_loading != a.catalog_loading || last_dl_error != a.catalog_error;

    if (entered || last_dl_query != a.dl_query || last_dl_filter_rev != a.catalog_filter_revision ||
        last_dl_loading != a.catalog_loading) {
        if (a.dl_query.empty()) {
            lv_label_set_text(ui_objs.dl_search_label, "Search titles...");
            lv_obj_set_style_text_color(ui_objs.dl_search_label, rgb(135, 160, 170), 0);
        } else {
            lv_label_set_text(ui_objs.dl_search_label, a.dl_query.c_str());
            lv_obj_set_style_text_color(ui_objs.dl_search_label, rgb(245, 250, 251), 0);
        }
        if (a.catalog_loaded) {
            const std::string cnt = std::to_string(a.filtered_catalog.size());
            lv_label_set_text(ui_objs.dl_search_count, cnt.c_str());
        } else {
            lv_label_set_text(ui_objs.dl_search_count, "");
        }
        lv_obj_align(ui_objs.dl_search_count, LV_ALIGN_RIGHT_MID, -sc(10), 0);
        last_dl_query = a.dl_query;
    }

    if (entered || last_dl_region != a.dl_region_index) {
        const std::string reg =
            std::string("Region: ") +
            kDownloadRegions[std::clamp(a.dl_region_index, 0, kDownloadRegionCount - 1)];
        lv_label_set_text(ui_objs.dl_region_label, reg.c_str());
        last_dl_region = a.dl_region_index;
    }

    if (entered || last_dl_focus != a.dl_focus) {
        auto style_ctrl = [](lv_obj_t *border, bool focused) {
            lv_obj_set_style_border_color(border,
                                          focused ? rgb(248, 252, 255) : rgb(255, 255, 255), 0);
            lv_obj_set_style_border_opa(border, focused ? 255 : 55, 0);
            lv_obj_set_style_border_width(border, sc_border(focused ? 2 : 1), 0);
        };
        style_ctrl(ui_objs.dl_search_border, a.dl_focus == DownloadFocus::Search);
        style_ctrl(ui_objs.dl_region_border, a.dl_focus == DownloadFocus::Region);
        style_ctrl(ui_objs.dl_refresh_border, a.dl_focus == DownloadFocus::Refresh);
    }

    const int count = static_cast<int>(a.filtered_catalog.size());
    constexpr int visible_rows = 5;
    if (count == 0) {
        for (int i = 0; i < visible_rows; ++i)
            set_visible(ui_objs.dl_rows[i].root, false);
        set_visible(ui_objs.dl_scrollbar_track, false);
        set_visible(ui_objs.dl_scrollbar_thumb, false);
        set_visible(ui_objs.dl_empty_box, true);

        const float ent = entrance(a, now, 60);
        set_pos_if_changed(ui_objs.dl_empty_box, sc(25), sc(112.0f + 10.0f * (1.0f - ent)));
        set_opa_if_changed(ui_objs.dl_empty_box, opa_from_float(ent));

        if (list_dirty) {
            if (a.catalog_loading) {
                lv_label_set_text(ui_objs.dl_empty_title, "Loading catalog...");
                lv_label_set_text(ui_objs.dl_empty_sub,
                                  "Downloading PSV_GAMES.tsv from nopaystation.com.");
            } else if (!a.catalog_error.empty() && !a.catalog_loaded) {
                lv_label_set_text(ui_objs.dl_empty_title, "Could not load catalog");
                lv_label_set_text(ui_objs.dl_empty_sub, a.catalog_error.c_str());
            } else {
                lv_label_set_text(ui_objs.dl_empty_title, "No matching titles");
                lv_label_set_text(ui_objs.dl_empty_sub,
                                  "Clear your search or switch the region filter.");
            }
        }
    } else {
        set_visible(ui_objs.dl_empty_box, false);
        if (a.dl_selected < dl_scroll_row)
            dl_scroll_row = a.dl_selected;
        if (a.dl_selected >= dl_scroll_row + visible_rows)
            dl_scroll_row = a.dl_selected - visible_rows + 1;
        dl_scroll_row = std::clamp(dl_scroll_row, 0, std::max(0, count - visible_rows));

        for (int i = 0; i < visible_rows; ++i) {
            const int idx = dl_scroll_row + i;
            auto &row = ui_objs.dl_rows[i];
            if (idx >= count) {
                set_visible(row.root, false);
                continue;
            }
            set_visible(row.root, true);
            const float show = entrance(a, now, 50 + i * 35);
            set_pos_if_changed(row.root, sc(25), sc(112.0f + i * 62.0f + 10.0f * (1.0f - show)));
            set_opa_if_changed(row.root, opa_from_float(show));

            if (list_dirty) {
                const auto &entry = a.catalog[a.filtered_catalog[idx]];
                const bool focused = (a.dl_focus == DownloadFocus::List && idx == a.dl_selected);
                const bool installed = a.is_game_installed(entry.title_id);

                lv_label_set_text(row.title, entry.name.c_str());
                update_meta_pairs(row.meta, entry);
                lv_obj_set_style_bg_color(row.root, focused ? rgb(30, 50, 63) : rgb(24, 40, 51), 0);
                lv_obj_set_style_border_color(row.border,
                                              focused ? rgb(248, 252, 255) : rgb(255, 255, 255), 0);
                lv_obj_set_style_border_opa(row.border, focused ? 255 : 55, 0);
                lv_obj_set_style_border_width(row.border, sc_border(focused ? 2 : 1), 0);

                if (installed) {
                    lv_label_set_text(row.badge_label, "INSTALLED");
                    lv_obj_set_style_bg_color(row.badge, rgb(28, 72, 52), 0);
                    lv_obj_set_style_text_color(row.badge_label, rgb(98, 212, 148), 0);
                } else if (focused) {
                    lv_label_set_text(row.badge_label, "INSTALL");
                    lv_obj_set_style_bg_color(row.badge, rgb(45, 212, 191), 0);
                    lv_obj_set_style_text_color(row.badge_label, rgb(7, 34, 31), 0);
                } else {
                    lv_label_set_text(row.badge_label, "GET");
                    lv_obj_set_style_bg_color(row.badge, rgb(40, 62, 74), 0);
                    lv_obj_set_style_text_color(row.badge_label, rgb(213, 232, 235), 0);
                }
                lv_obj_align(row.badge, LV_ALIGN_RIGHT_MID, -sc(14), 0);
            }
        }

        const bool need_scroll = count > visible_rows;
        set_visible(ui_objs.dl_scrollbar_track, need_scroll);
        set_visible(ui_objs.dl_scrollbar_thumb, need_scroll);
        if (need_scroll) {
            constexpr float track_h = 304.0f;
            const float thumb_h =
                std::max(28.0f, track_h * static_cast<float>(visible_rows) / count);
            const float max_scroll = static_cast<float>(count - visible_rows);
            const float thumb_y = 112.0f + (track_h - thumb_h) * (dl_scroll_row / max_scroll);
            lv_obj_set_height(ui_objs.dl_scrollbar_thumb, sc(thumb_h));
            set_pos_if_changed(ui_objs.dl_scrollbar_thumb, sc(626), sc(thumb_y));
        }
    }

    // On-screen keyboard overlay
    if (entered || last_osk_open != a.dl_osk_open || last_osk_row != a.dl_osk_row ||
        last_osk_col != a.dl_osk_col || last_dl_filter_rev != a.catalog_filter_revision) {
        auto &osk = ui_objs.dl_osk;
        set_visible(osk.backdrop, a.dl_osk_open);
        if (a.dl_osk_open) {
            const std::string preview = a.dl_query + "_";
            lv_label_set_text(osk.input_label, preview.c_str());
            auto style_key = [](OskKeyWidget &kw, bool active) {
                lv_obj_set_style_bg_color(
                    kw.box, active ? rgb(225, 237, 239) : rgb(34, 54, 67), 0);
                lv_obj_set_style_text_color(
                    kw.label, active ? rgb(14, 28, 35) : rgb(225, 237, 239), 0);
                if (kw.hint_box) {
                    lv_obj_set_style_bg_color(
                        kw.hint_box, active ? rgb(198, 215, 220) : rgb(20, 35, 45), 0);
                    lv_obj_set_style_border_color(
                        kw.hint_box, active ? rgb(14, 28, 35) : rgb(135, 174, 185), 0);
                    lv_obj_set_style_border_opa(kw.hint_box, active ? 90 : 120, 0);
                    lv_obj_set_style_text_color(
                        kw.hint_label, active ? rgb(14, 28, 35) : rgb(174, 198, 208), 0);
                }
            };
            for (int r = 0; r < 4; ++r) {
                for (int c = 0; c < 10; ++c)
                    style_key(osk.char_keys[r][c], a.dl_osk_row == r && a.dl_osk_col == c);
            }
            for (int c = 0; c < 4; ++c)
                style_key(osk.action_keys[c], a.dl_osk_row == 4 && a.dl_osk_col == c);
        }
        last_osk_open = a.dl_osk_open;
        last_osk_row = a.dl_osk_row;
        last_osk_col = a.dl_osk_col;
    }

    // Confirm / Progress modal
    if (entered || last_dl_modal != a.dl_modal || last_dl_prog_rev != a.dl_progress_revision ||
        last_dl_cancelling != a.dl_cancelling) {
        auto &m = ui_objs.dl_modal;
        set_visible(m.backdrop, a.dl_modal != DownloadModal::None);
        if (a.dl_modal != DownloadModal::None && a.dl_target.has_value()) {
            const auto &t = *a.dl_target;
            lv_label_set_text(m.title, t.name.c_str());
            update_meta_pairs(m.meta, t);

            const bool is_prog = (a.dl_modal == DownloadModal::Progress);
            set_visible(m.bar_track, is_prog);
            set_visible(m.confirm_icon, !is_prog);
            set_visible(m.confirm_label, !is_prog);

            const int32_t right_edge = sc(416);
            const int32_t icon_w = sc(22), icon_gap = sc(8), pair_gap = sc(22);
            lv_point_t cancel_sz{};
            lv_text_get_size(&cancel_sz, "CANCEL", fonts.bold_16, 0, 0, LV_COORD_MAX,
                             LV_TEXT_FLAG_NONE);
            const int32_t cancel_x = right_edge - (icon_w + icon_gap + cancel_sz.x);
            lv_obj_set_pos(m.cancel_icon, cancel_x, sc(154));
            lv_obj_set_pos(m.cancel_label, cancel_x + icon_w + icon_gap, sc(156));

            if (!is_prog) {
                lv_label_set_text(
                    m.body,
                    "Downloads .pkg from PlayStation CDN and installs to your library.");
                lv_point_t ok_sz{};
                lv_text_get_size(&ok_sz, "INSTALL", fonts.bold_16, 0, 0, LV_COORD_MAX,
                                 LV_TEXT_FLAG_NONE);
                const int32_t ok_x = cancel_x - pair_gap - (icon_w + icon_gap + ok_sz.x);
                lv_obj_set_pos(m.confirm_icon, ok_x, sc(154));
                lv_obj_set_pos(m.confirm_label, ok_x + icon_w + icon_gap, sc(156));
                set_visible(m.cancel_icon, true);
                set_visible(m.cancel_label, true);
            } else {
                lv_label_set_text(m.body, a.dl_status_text.empty() ? "Preparing..."
                                                                   : a.dl_status_text.c_str());
                const float frac = a.dl_progress >= 0.0f ? std::clamp(a.dl_progress, 0.0f, 1.0f) : 0.25f;
                lv_obj_set_width(m.bar_fill, sc(392.0f * frac));
                const bool show_cancel = !a.dl_cancelling;
                set_visible(m.cancel_icon, show_cancel);
                set_visible(m.cancel_label, show_cancel);
            }
        }
        last_dl_modal = a.dl_modal;
        last_dl_prog_rev = a.dl_progress_revision;
        last_dl_cancelling = a.dl_cancelling;
    }

    last_dl_revision = a.catalog_revision;
    last_dl_filter_rev = a.catalog_filter_revision;
    last_dl_games_rev = a.games_revision;
    last_dl_selected = a.dl_selected;
    last_dl_focus = a.dl_focus;
    last_dl_loading = a.catalog_loading;
    last_dl_error = a.catalog_error;
}

void sync_web_ui(const State &a, Uint32 now)
{
    const float heading = entrance(a, now);
    const float head_off = 10.0f * (1.0f - heading);
    set_opa_if_changed(ui_objs.web_subtitle, opa_from_float(heading));
    set_pos_if_changed(ui_objs.web_subtitle, sc(25), sc(68.0f + head_off));

    const bool web_on = a.web_server_running();
    const std::string web_url = a.web_server_url();
    const bool mode_entered = (last_mode != ViewMode::WebUI);

    const float show = entrance(a, now, 90);
    auto &card = ui_objs.web_card;
    set_pos_if_changed(card.root, sc(25), sc(112.0f + 12.0f * (1.0f - show)));
    set_opa_if_changed(card.root, opa_from_float(show));

    if (last_web_running != web_on || last_web_url != web_url || mode_entered) {
        lv_obj_set_style_bg_color(card.root, web_on ? rgb(20, 62, 72) : rgb(24, 40, 51), 0);
        lv_obj_set_style_border_color(card.border,
                                      web_on ? rgb(45, 212, 191) : rgb(241, 248, 250), 0);
        set_visible(card.url, web_on && !web_url.empty());
        if (web_on && !web_url.empty())
            lv_label_set_text(card.url, web_url.c_str());
        lv_obj_set_style_bg_color(card.badge, web_on ? rgb(45, 212, 191) : rgb(255, 255, 255), 0);
        lv_obj_set_style_bg_opa(card.badge, web_on ? 255 : 24, 0);
        lv_label_set_text(card.badge_label, web_on ? "ON" : "OFF");
        lv_obj_set_style_text_color(card.badge_label,
                                    web_on ? rgb(7, 34, 31) : rgb(199, 218, 224), 0);
        last_web_running = web_on;
        last_web_url = web_url;
    }
}

void sync_game_info(const State &a, Uint32 now)
{
    if (a.info_game < 0 || a.info_game >= static_cast<int>(a.games.size()))
        return;
    const auto &game = a.games[a.info_game];

    const bool rebuilt = (last_info_game != a.info_game || last_info_revision != a.games_revision ||
                          last_mode != ViewMode::GameInfo);
    if (rebuilt) {
        const fs::path icon_path = game_info_icon(game);
        int iw = 0, ih = 0;
        int disp_w = static_cast<int>(info_icon_slot_w);
        int disp_h = static_cast<int>(info_icon_slot_h);
        if (probe_image_size(icon_path, iw, ih)) {
            const float scale = std::min(info_icon_slot_w / static_cast<float>(iw),
                                         info_icon_slot_h / static_cast<float>(ih));
            disp_w = std::max(1, static_cast<int>(std::lround(iw * scale)));
            disp_h = std::max(1, static_cast<int>(std::lround(ih * scale)));
        }
        info_icon_x = info_icon_slot_x +
                      (info_icon_slot_w - static_cast<float>(disp_w)) * 0.5f;
        info_icon_y = info_icon_slot_y;
        lv_obj_set_size(ui_objs.info_icon_card, sc(disp_w), sc(disp_h));
        lv_obj_set_size(ui_objs.info_icon_img, sc(disp_w), sc(disp_h));
        lv_obj_set_size(ui_objs.info_icon_border, sc(disp_w), sc(disp_h));

        ui_objs.info_icon_ref = get_cached_image(icon_path, sc(disp_w), sc(disp_h));
        if (ui_objs.info_icon_ref && ui_objs.info_icon_ref->valid()) {
            lv_image_set_src(ui_objs.info_icon_img, &ui_objs.info_icon_ref->dsc);
            set_visible(ui_objs.info_icon_img, true);
            set_visible(ui_objs.info_icon_fallback, false);
        } else {
            set_visible(ui_objs.info_icon_img, false);
            lv_label_set_text(ui_objs.info_icon_fallback, game.title_id.c_str());
            set_visible(ui_objs.info_icon_fallback, true);
        }

        lv_label_set_text(ui_objs.info_badge_id_label, game.title_id.c_str());

        set_visible(ui_objs.info_badge_cat, !game.category.empty());
        if (!game.category.empty())
            lv_label_set_text(ui_objs.info_badge_cat_label, game.category.c_str());

        set_visible(ui_objs.info_badge_rating, !game.rating.empty());
        if (!game.rating.empty())
            lv_label_set_text(ui_objs.info_badge_rating_label, game.rating.c_str());

        const char *description = game.description.empty() ? "No description available."
                                                           : game.description.c_str();
        lv_label_set_text(ui_objs.info_desc, description);
        {
            /* Measured rather than left to the layout pass: the row below needs
               the height now, and a short description should not leave the
               buttons floating under an empty box. */
            lv_point_t text_size;
            lv_text_get_size(&text_size, description, fonts.reg_16, 0, 0, sc(info_desc_w),
                             LV_TEXT_FLAG_NONE);
            int32_t height = std::clamp<int32_t>(text_size.y, 0, sc(info_desc_max_h));
            const int32_t button_y = sc(info_desc_y) + height + sc(info_btn_gap);

            lv_obj_set_height(ui_objs.info_desc, height);
            lv_obj_set_pos(ui_objs.info_play_btn, sc(info_desc_x), button_y);
            lv_obj_set_pos(ui_objs.info_settings_btn,
                           sc(info_desc_x + info_btn_w + info_btn_gap_x), button_y);
        }

        ui_objs.info_shots.clear();
        lv_obj_clean(ui_objs.info_shot_strip);
        const auto media = gallery_media(game);
        const int shot_count = static_cast<int>(media.size());
        for (int i = 0; i < shot_count; ++i) {
            ScreenshotCard scard;
            scard.root = make_box(ui_objs.info_shot_strip, i * 276, 0, 264, 148, rgb(24, 40, 51),
                                  255, 6);
            lv_obj_set_style_clip_corner(scard.root, true, 0);
            scard.art_ref = get_cached_image(media[i], sc(264), sc(148));
            scard.img = lv_image_create(scard.root);
            init_clean_obj(scard.img, 0, 0, 264, 148);
            if (scard.art_ref && scard.art_ref->valid())
                lv_image_set_src(scard.img, &scard.art_ref->dsc);
            scard.border = make_box(scard.root, 0, 0, 264, 148, rgb(0, 0, 0), LV_OPA_TRANSP, 6);
            lv_obj_set_style_border_color(scard.border, rgb(255, 255, 255), 0);
            lv_obj_set_style_border_opa(scard.border, 55, 0);
            lv_obj_set_style_border_width(scard.border, sc_border(1), 0);
            ui_objs.info_shots.push_back(std::move(scard));
        }

        set_visible(ui_objs.info_shot_empty, shot_count == 0);
        set_visible(ui_objs.info_shot_strip, shot_count > 0);
        set_visible(ui_objs.info_shot_count, shot_count > 0);
        info_shot_scroll = 0;
        last_info_game = a.info_game;
        last_info_revision = a.games_revision;
    }

    const float top_ent = entrance(a, now);
    set_opa_if_changed(ui_objs.info_icon_card, opa_from_float(top_ent));
    set_pos_if_changed(ui_objs.info_icon_card, sc(info_icon_x),
                       sc(info_icon_y + 8.0f * (1.0f - top_ent)));

    if (rebuilt || last_info_focus != a.info_focus) {
        auto style_action_btn = [](lv_obj_t *btn, lv_obj_t *lbl, bool focused) {
            lv_obj_set_style_bg_color(btn, focused ? rgb(225, 237, 239) : rgb(40, 62, 74), 0);
            lv_obj_set_style_text_color(lbl, focused ? rgb(14, 28, 35) : rgb(225, 236, 239), 0);
            lv_obj_set_style_border_color(btn, focused ? rgb(248, 252, 255) : rgb(140, 173, 184), 0);
            lv_obj_set_style_border_opa(btn, focused ? 255 : 90, 0);
            lv_obj_set_style_border_width(btn, sc_border(focused ? 2 : 1), 0);
        };
        style_action_btn(ui_objs.info_play_btn, ui_objs.info_play_label,
                         a.info_focus == GameInfoFocus::Play);
        style_action_btn(ui_objs.info_settings_btn, ui_objs.info_settings_label,
                         a.info_focus == GameInfoFocus::Settings);
    }

    const int shot_count = static_cast<int>(ui_objs.info_shots.size());
    if (shot_count > 0) {
        if (a.screenshot_index < info_shot_scroll)
            info_shot_scroll = a.screenshot_index;
        if (a.screenshot_index >= info_shot_scroll + 2)
            info_shot_scroll = a.screenshot_index - 1;
        info_shot_scroll = std::clamp(info_shot_scroll, 0, std::max(0, shot_count - 2));

        const float shot_ent = entrance(a, now, 120);
        set_opa_if_changed(ui_objs.info_shot_strip, opa_from_float(shot_ent));
        set_pos_if_changed(ui_objs.info_shot_strip, sc(25), sc(268.0f + 8.0f * (1.0f - shot_ent)));

        for (int i = 0; i < shot_count; ++i) {
            auto &scard = ui_objs.info_shots[i];
            set_pos_if_changed(scard.root, sc((i - info_shot_scroll) * 276), 0);
            if (rebuilt || last_info_focus != a.info_focus ||
                last_info_shot_idx != a.screenshot_index) {
                const bool active =
                    (a.info_focus == GameInfoFocus::Screenshots && i == a.screenshot_index);
                lv_obj_set_style_border_color(scard.border,
                                              active ? rgb(248, 252, 255) : rgb(255, 255, 255), 0);
                lv_obj_set_style_border_opa(scard.border, active ? 255 : 55, 0);
                lv_obj_set_style_border_width(scard.border, sc_border(active ? 2 : 1), 0);
            }
        }
        if (rebuilt || last_info_shot_idx != a.screenshot_index) {
            const std::string ratio =
                std::to_string(a.screenshot_index + 1) + " / " + std::to_string(shot_count);
            lv_label_set_text(ui_objs.info_shot_count, ratio.c_str());
            lv_obj_align(ui_objs.info_shot_count, LV_ALIGN_TOP_RIGHT, -sc(25), sc(242));
        }
    }

    last_info_focus = a.info_focus;
    last_info_shot_idx = a.screenshot_index;
}

void sync_game_settings(const State &a, Uint32 now)
{
    if (a.info_game < 0 || a.info_game >= static_cast<int>(a.games.size()))
        return;
    const auto &game = a.games[a.info_game];

    const float head_ent = entrance(a, now);
    const float head_off = 8.0f * (1.0f - head_ent);
    set_opa_if_changed(ui_objs.settings_subtitle, opa_from_float(head_ent));
    set_pos_if_changed(ui_objs.settings_subtitle, sc(25), sc(68.0f + head_off));
    set_opa_if_changed(ui_objs.settings_file_badge, opa_from_float(head_ent));
    lv_obj_align(ui_objs.settings_file_badge, LV_ALIGN_TOP_RIGHT, -sc(25), sc(66.0f + head_off));

    const bool changed = (last_settings_game != a.info_game ||
                          last_settings_revision != a.settings_revision ||
                          last_settings_focus != a.game_settings_focus ||
                          last_mode != ViewMode::GameSettings);

    if (last_settings_game != a.info_game || last_mode != ViewMode::GameSettings) {
        const std::string sub = game.name + " (" + game.title_id + ")";
        lv_label_set_text(ui_objs.settings_subtitle, sub.c_str());
    }

    for (int i = 0; i < State::game_setting_count; ++i) {
        const float show = entrance(a, now, 60 + i * 70);
        auto &row = ui_objs.settings_rows[i];
        set_pos_if_changed(row.root, sc(25),
                           sc(settings_row_top + i * settings_row_step + 10.0f * (1.0f - show)));
        set_opa_if_changed(row.root, opa_from_float(show));

        if (changed) {
            const bool focused = (a.game_settings_focus == i);

            lv_obj_set_style_bg_color(row.root, focused ? rgb(30, 50, 63) : rgb(24, 40, 51), 0);
            lv_obj_set_style_border_color(row.border,
                                          focused ? rgb(248, 252, 255) : rgb(255, 255, 255), 0);
            lv_obj_set_style_border_opa(row.border, focused ? 255 : 55, 0);
            lv_obj_set_style_border_width(row.border, sc_border(focused ? 2 : 1), 0);

            if (row.mode_pill) {
                const MsaaMode mode = game.settings.msaa;
                static constexpr const char *kModeText[] = { "Auto", "On", "Off" };
                lv_color_t fill = rgb(42, 66, 80);

                if (mode == MsaaMode::On)
                    fill = rgb(45, 212, 191);
                else if (mode == MsaaMode::Off)
                    fill = rgb(28, 45, 56);

                lv_obj_set_style_bg_color(row.mode_pill, fill, 0);
                lv_obj_set_style_border_color(row.mode_pill,
                                              focused ? rgb(248, 252, 255) : rgb(140, 173, 184), 0);
                lv_obj_set_style_border_opa(row.mode_pill, focused ? 200 : 90, 0);
                lv_obj_set_style_border_width(row.mode_pill, sc_border(1), 0);
                lv_label_set_text(row.mode_label, kModeText[static_cast<int>(mode)]);
                lv_obj_set_style_text_color(
                    row.mode_label,
                    mode == MsaaMode::On ? rgb(7, 34, 31) : rgb(225, 237, 239), 0);
            } else {
                const bool enabled = game.settings.value_at(i);

                lv_obj_set_style_bg_color(row.switch_track,
                                          enabled ? rgb(45, 212, 191) : rgb(42, 66, 80), 0);
                lv_obj_set_style_bg_color(row.switch_thumb,
                                          enabled ? rgb(255, 255, 255) : rgb(199, 218, 224), 0);
                set_pos_if_changed(row.switch_thumb, sc(enabled ? 30.0f : 4.0f), sc(4.0f));
            }
        }
    }

    const float note_ent = entrance(a, now, 200);
    set_opa_if_changed(ui_objs.settings_note, opa_from_float(note_ent));
    set_pos_if_changed(ui_objs.settings_note, sc(25),
                       sc(settings_note_top + 8.0f * (1.0f - note_ent)));

    last_settings_game = a.info_game;
    last_settings_revision = a.settings_revision;
    last_settings_focus = a.game_settings_focus;
}

void flush_cb(lv_display_t *disp, const lv_area_t *, uint8_t *)
{
    if (lv_display_flush_is_last(disp))
        frame_flushed = true;
    lv_display_flush_ready(disp);
}

void destroy_fonts()
{
    auto drop = [](lv_font_t *&f) {
        if (f) {
            lv_tiny_ttf_destroy(f);
            f = nullptr;
        }
    };
    drop(fonts.reg_14);
    drop(fonts.reg_16);
    drop(fonts.reg_18);
    drop(fonts.bold_12);
    drop(fonts.bold_14);
    drop(fonts.bold_16);
    drop(fonts.bold_18);
    drop(fonts.bold_20);
    drop(fonts.bold_22);
    drop(fonts.bold_24);
    drop(fonts.bold_26);
    drop(fonts.bold_28);
    drop(fonts.icon_14);
    drop(fonts.icon_18);
}

bool init_fonts()
{
    auto mk = [](const unsigned char *data, size_t size, int32_t px) {
        return lv_tiny_ttf_create_data(data, size, sc(static_cast<float>(px)));
    };
    fonts.reg_14 = mk(inter_font, sizeof(inter_font), 14);
    fonts.reg_16 = mk(inter_font, sizeof(inter_font), 16);
    fonts.reg_18 = mk(inter_font, sizeof(inter_font), 18);
    fonts.bold_12 = mk(inter_bold, sizeof(inter_bold), 12);
    fonts.bold_14 = mk(inter_bold, sizeof(inter_bold), 14);
    fonts.bold_16 = mk(inter_bold, sizeof(inter_bold), 16);
    fonts.bold_18 = mk(inter_bold, sizeof(inter_bold), 18);
    fonts.bold_20 = mk(inter_bold, sizeof(inter_bold), 20);
    fonts.bold_22 = mk(inter_bold, sizeof(inter_bold), 22);
    fonts.bold_24 = mk(inter_bold, sizeof(inter_bold), 24);
    fonts.bold_26 = mk(inter_bold, sizeof(inter_bold), 26);
    fonts.bold_28 = mk(inter_bold, sizeof(inter_bold), 28);
    fonts.icon_14 = mk(lucide_font, sizeof(lucide_font), 14);
    fonts.icon_18 = mk(lucide_font, sizeof(lucide_font), 18);
    return fonts.reg_14 && fonts.reg_16 && fonts.reg_18 && fonts.bold_12 && fonts.bold_14 &&
           fonts.bold_16 && fonts.bold_18 && fonts.bold_20 && fonts.bold_22 && fonts.bold_24 &&
           fonts.bold_26 && fonts.bold_28 && fonts.icon_14 && fonts.icon_18;
}
} // namespace

bool initialize(const std::filesystem::path &logo_path, int drawable_width, int drawable_height,
                std::string &warning)
{
    ui_scale = std::max(1.0f, std::min(static_cast<float>(drawable_width) / screen_width,
                                       static_cast<float>(drawable_height) / screen_height));
    fb_w = sc(screen_width);
    fb_h = sc(screen_height);
    fb_stride = fb_w * 4;

    lv_init();
    lv_tick_set_cb(SDL_GetTicks);

    framebuffer_data.assign(static_cast<size_t>(fb_stride) * fb_h, 0);
    display = lv_display_create(fb_w, fb_h);
    if (!display) {
        shutdown();
        return false;
    }
    lv_display_set_color_format(display, LV_COLOR_FORMAT_XRGB8888);
    lv_display_set_buffers(display, framebuffer_data.data(), nullptr, framebuffer_data.size(),
                           LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(display, flush_cb);

    if (!init_fonts()) {
        shutdown();
        return false;
    }

    if (!logo_path.empty()) {
        ImageBuffer raw_logo;
        try {
            if (load_logo(logo_path, raw_logo)) {
                resize_argb8888_contain(raw_logo, sc(26), custom_logo_header);
                resize_argb8888_contain(raw_logo, sc(72), custom_logo_splash);
            }
        } catch (const std::exception &error) {
            fprintf(stderr, "Could not load logo %s: %s\n", logo_path.string().c_str(), error.what());
        }
        if (!custom_logo_header.valid() || !custom_logo_splash.valid()) {
            custom_logo_header.reset();
            custom_logo_splash.reset();
            fprintf(stderr, "Could not load PNG or SVG logo: %s\n", logo_path.string().c_str());
            warning = "Could not load logo; using the built-in logo.";
        }
    }

    const int icon_size = sc(22);
    build_footer_icon(icon_dpad, 'D', icon_size);
    build_footer_icon(icon_key_a, 'A', icon_size);
    build_footer_icon(icon_key_b, 'B', icon_size);

    create_ui_tree();
    return true;
}

void shutdown()
{
    destroy_fonts();
    if (display) {
        lv_deinit();
        display = nullptr;
    }
    framebuffer_data.clear();
    ui_objs.recent_cards.clear();
    ui_objs.all_cards.clear();
    ui_objs.info_shots.clear();
    ui_objs.info_icon_ref.reset();
    image_cache.clear();
    image_lru.clear();
    custom_logo_header.reset();
    custom_logo_splash.reset();
    icon_dpad.reset();
    icon_key_a.reset();
    icon_key_b.reset();
    ui_objs = {};
    last_mode = ViewMode::None;
    last_confirm = ConfirmKind::None;
    last_games_revision = -1;
    last_settings_game = -1;
    last_settings_revision = -1;
    last_settings_focus = -1;
    last_dl_revision = -1;
    last_dl_filter_rev = -1;
    last_dl_games_rev = -1;
    last_dl_selected = -1;
    last_dl_focus = DownloadFocus::List;
    last_dl_region = -1;
    last_dl_loading = false;
    last_dl_error.clear();
    last_dl_query.clear();
    dl_scroll_row = 0;
    last_osk_open = false;
    last_osk_row = -1;
    last_osk_col = -1;
    last_dl_modal = DownloadModal::None;
    last_dl_prog_rev = -1;
    last_dl_cancelling = false;
    last_footer_select.clear();
    last_footer_back.clear();
}

void sync(const State &a)
{
    const Uint32 now = SDL_GetTicks();
    ViewMode mode = ViewMode::Home;
    if (!a.config_error.empty())
        mode = ViewMode::Error;
    else if (now - a.start < splash_duration)
        mode = ViewMode::Splash;
    else if (a.screen == Screen::AllGames)
        mode = ViewMode::AllGames;
    else if (a.screen == Screen::Downloader)
        mode = ViewMode::Downloader;
    else if (a.screen == Screen::WebUI)
        mode = ViewMode::WebUI;
    else if (a.screen == Screen::GameInfo)
        mode = ViewMode::GameInfo;
    else if (a.screen == Screen::GameSettings)
        mode = ViewMode::GameSettings;

    if (mode != last_mode) {
        set_visible(ui_objs.error_layer, mode == ViewMode::Error);
        set_visible(ui_objs.splash_layer, mode == ViewMode::Splash);
        const bool show_main = (mode != ViewMode::Error && mode != ViewMode::Splash);
        set_visible(ui_objs.main_layer, show_main);
        set_visible(ui_objs.home_layer, mode == ViewMode::Home);
        set_visible(ui_objs.all_layer, mode == ViewMode::AllGames);
        set_visible(ui_objs.dl_layer, mode == ViewMode::Downloader);
        set_visible(ui_objs.web_layer, mode == ViewMode::WebUI);
        set_visible(ui_objs.info_layer, mode == ViewMode::GameInfo);
        set_visible(ui_objs.settings_layer, mode == ViewMode::GameSettings);
    }

    if (mode == ViewMode::Error) {
        if (last_config_error != a.config_error) {
            lv_label_set_text(ui_objs.error_body, a.config_error.c_str());
            last_config_error = a.config_error;
        }
        last_mode = mode;
        return;
    }

    if (mode == ViewMode::Splash) {
        const Uint32 elapsed = now - a.start;
        const float appear = ease_out(elapsed / 600.0f);
        set_opa_if_changed(ui_objs.splash_brand.box, opa_from_float(appear));
        set_pos_if_changed(ui_objs.splash_brand.box, sc(284), sc(170.0f + 12.0f * (1.0f - appear)));
        const int32_t bar_w =
            sc(160.0f * ease_out(elapsed / static_cast<float>(splash_duration)));
        if (lv_obj_get_width(ui_objs.splash_fill) != bar_w)
            lv_obj_set_width(ui_objs.splash_fill, bar_w);
        last_mode = mode;
        return;
    }

    if (last_games_revision != a.games_revision)
        rebuild_game_lists(a);

    update_header_and_footer(a);

    if (mode == ViewMode::Home)
        sync_home(a, now);
    else if (mode == ViewMode::AllGames)
        sync_all_games(a, now);
    else if (mode == ViewMode::Downloader)
        sync_downloader(a, now);
    else if (mode == ViewMode::WebUI)
        sync_web_ui(a, now);
    if (mode == ViewMode::GameInfo)
        sync_game_info(a, now);
    else if (mode == ViewMode::GameSettings)
        sync_game_settings(a, now);

    float toast_p = 0.0f;
    if (!a.toast.empty()) {
        if (a.toast_hide_start != 0) {
            toast_p = 1.0f - ease_out(static_cast<float>(now - a.toast_hide_start) /
                                      static_cast<float>(State::toast_anim_duration));
        } else {
            toast_p = ease_out(static_cast<float>(now - a.toast_start) /
                               static_cast<float>(State::toast_anim_duration));
        }
    }
    if (toast_p <= 0.0f) {
        set_visible(ui_objs.toast.root, false);
        last_toast_text.clear();
    } else {
        if (last_toast_text != a.toast || last_toast_kind != a.toast_kind) {
            const ToastAppearance style = toast_appearance(a.toast_kind);
            lv_obj_set_style_border_color(ui_objs.toast.root, style.accent, 0);
            lv_obj_set_style_text_color(ui_objs.toast.icon, style.accent, 0);
            lv_label_set_text(ui_objs.toast.icon, style.glyph);

            lv_point_t sz{};
            lv_text_get_size(&sz, a.toast.c_str(), fonts.reg_16, 0, 0, LV_COORD_MAX,
                             LV_TEXT_FLAG_NONE);
            const int32_t pill_w = std::clamp(sc(58) + sz.x, sc(140), sc(580));
            ui_objs.toast.width = pill_w;
            lv_obj_set_width(ui_objs.toast.root, pill_w);
            lv_obj_set_width(ui_objs.toast.label, pill_w - sc(58));
            lv_label_set_text(ui_objs.toast.label, a.toast.c_str());
            last_toast_text = a.toast;
            last_toast_kind = a.toast_kind;
        }
        set_visible(ui_objs.toast.root, true);
        set_opa_if_changed(ui_objs.toast.root, opa_from_float(toast_p));
        const float y_off = (a.toast_hide_start != 0) ? 8.0f * (1.0f - toast_p)
                                                      : 12.0f * (1.0f - toast_p);
        set_pos_if_changed(ui_objs.toast.root, (sc(screen_width) - ui_objs.toast.width) / 2,
                           sc(384.0f + y_off));
    }

    float confirm_p = 0.0f;
    if (a.confirm != ConfirmKind::None) {
        confirm_p = a.confirm_start
                        ? ease_out(static_cast<float>(now - a.confirm_start) /
                                   static_cast<float>(State::confirm_duration))
                        : 1.0f;
    } else if (a.confirm_start && now - a.confirm_start < State::confirm_duration) {
        confirm_p = 1.0f - ease_out(static_cast<float>(now - a.confirm_start) /
                                    static_cast<float>(State::confirm_duration));
    }

    if (confirm_p <= 0.0f) {
        if (last_confirm != ConfirmKind::None || last_mode == ViewMode::None) {
            set_confirm_modal(ui_objs.confirm_modal, false, "", "", "", "");
            last_confirm = ConfirmKind::None;
        }
    } else {
        const ConfirmKind kind =
            a.confirm != ConfirmKind::None ? a.confirm : a.previous_confirm;
        if (kind != last_confirm ||
            lv_obj_has_flag(ui_objs.confirm_modal.backdrop, LV_OBJ_FLAG_HIDDEN)) {
            if (kind == ConfirmKind::Quit) {
                set_confirm_modal(ui_objs.confirm_modal, true, "Quit V2N Launcher?",
                                  "Are you sure you want to exit the launcher?", "QUIT", "CANCEL");
            }
            last_confirm = kind;
        }
        const lv_opa_t back_opa = static_cast<lv_opa_t>(std::lround(185.0f * confirm_p));
        if (lv_obj_get_style_bg_opa(ui_objs.confirm_modal.backdrop, LV_PART_MAIN) != back_opa)
            lv_obj_set_style_bg_opa(ui_objs.confirm_modal.backdrop, back_opa, 0);
        set_opa_if_changed(ui_objs.confirm_modal.card, opa_from_float(confirm_p));
        set_pos_if_changed(ui_objs.confirm_modal.card, sc(110),
                           sc(152.0f + 12.0f * (1.0f - confirm_p)));
    }

    last_mode = mode;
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

int render_width()
{
    return fb_w;
}

int render_height()
{
    return fb_h;
}

} // namespace launcher::ui
