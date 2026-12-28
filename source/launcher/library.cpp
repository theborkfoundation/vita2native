#include "library.h"

#include <toml++/toml.hpp>
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <strings.h>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <system_error>

namespace launcher
{
namespace fs = std::filesystem;

namespace
{
std::string to_lower(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

bool has_wildcard(const std::string &s)
{
    return s.find('*') != std::string::npos || s.find('?') != std::string::npos;
}

bool wildcard_match(const char *pat, const char *str)
{
    const char *star = nullptr;
    const char *ss = str;
    while (*str) {
        if (*pat == '?' || *pat == *str) {
            ++pat;
            ++str;
        } else if (*pat == '*') {
            star = pat++;
            ss = str;
        } else if (star) {
            pat = star + 1;
            str = ++ss;
        } else {
            return false;
        }
    }
    while (*pat == '*')
        ++pat;
    return *pat == '\0';
}

bool is_supported_image(const fs::path &p)
{
    const std::string ext = to_lower(p.extension().string());
    return ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".bmp" || ext == ".tga";
}

void expand_glob_parts(const fs::path &dir, const std::vector<std::string> &parts, size_t idx,
                       bool filter_images, std::vector<fs::path> &out)
{
    if (idx == parts.size()) {
        std::error_code ec;
        if (fs::is_regular_file(dir, ec) && (!filter_images || is_supported_image(dir)))
            out.push_back(dir);
        return;
    }

    const std::string &part = parts[idx];
    if (part.empty() || part == ".") {
        expand_glob_parts(dir, parts, idx + 1, filter_images, out);
        return;
    }
    if (part == "**") {
        expand_glob_parts(dir, parts, idx + 1, filter_images, out);
        std::error_code ec;
        fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end;
        while (!ec && it != end) {
            std::error_code e;
            if (it->is_directory(e))
                expand_glob_parts(it->path(), parts, idx, filter_images, out);
            it.increment(ec);
        }
        return;
    }

    if (!has_wildcard(part)) {
        const fs::path next = dir / part;
        std::error_code ec;
        if (idx + 1 == parts.size()) {
            if (fs::is_regular_file(next, ec))
                out.push_back(next);
        } else if (fs::is_directory(next, ec)) {
            expand_glob_parts(next, parts, idx + 1, filter_images, out);
        }
        return;
    }

    std::error_code ec;
    fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end;
    while (!ec && it != end) {
        const fs::path p = it->path();
        const std::string fname = p.filename().string();
        if (!fname.empty() && fname[0] != '.' && wildcard_match(part.c_str(), fname.c_str())) {
            std::error_code e;
            if (idx + 1 == parts.size()) {
                if (it->is_regular_file(e) && (!filter_images || is_supported_image(p)))
                    out.push_back(p);
            } else if (it->is_directory(e)) {
                expand_glob_parts(p, parts, idx + 1, filter_images, out);
            }
        }
        it.increment(ec);
    }
}

std::vector<fs::path> resolve_media_glob(const fs::path &game_dir, const std::string &pattern)
{
    std::vector<fs::path> out;
    if (pattern.empty())
        return out;

    fs::path p(pattern);
    fs::path root = game_dir;
    if (p.is_absolute()) {
        root = p.root_path();
        p = p.relative_path();
    }

    std::vector<std::string> parts;
    bool used_wildcard = false;
    for (const auto &comp : p) {
        const std::string s = comp.string();
        if (s.empty() || s == "." || s == "/")
            continue;
        if (s == "..")
            return out;
        if (has_wildcard(s))
            used_wildcard = true;
        parts.push_back(s);
    }
    if (parts.empty())
        return out;

    expand_glob_parts(root, parts, 0, used_wildcard, out);
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

const toml::node *find_key(const toml::table &root, const char *section_a, const char *section_b,
                           const char *key)
{
    if (const auto *n = root.get(key))
        return n;
    if (section_a) {
        if (const auto *t = root.get_as<toml::table>(section_a)) {
            if (const auto *n = t->get(key))
                return n;
        }
    }
    if (section_b) {
        if (const auto *t = root.get_as<toml::table>(section_b)) {
            if (const auto *n = t->get(key))
                return n;
        }
    }
    return nullptr;
}

std::string read_string_value(const toml::node *node)
{
    if (!node)
        return {};
    if (auto s = node->value<std::string>())
        return *s;
    if (auto i = node->value<int64_t>())
        return std::to_string(*i);
    if (auto d = node->value<double>()) {
        std::ostringstream oss;
        oss << std::setprecision(4) << *d;
        return oss.str();
    }
    return {};
}

bool read_bool_setting(const toml::table &root, const char *key, const char *alias,
                       bool fallback = false)
{
    auto lookup = [&](const char *name) -> const toml::node * {
        if (!name)
            return nullptr;
        if (const auto *t = root.get_as<toml::table>("settings")) {
            if (const auto *n = t->get(name))
                return n;
        }
        if (const auto *t = root.get_as<toml::table>("game")) {
            if (const auto *n = t->get(name))
                return n;
        }
        return root.get(name);
    };

    const toml::node *node = lookup(key);
    if (!node)
        node = lookup(alias);
    if (!node)
        return fallback;
    if (auto b = node->value<bool>())
        return *b;
    if (auto i = node->value<int64_t>())
        return *i != 0;
    return fallback;
}

/* [settings] msaa = "auto" | "on" | "off"; anything else is auto. */
MsaaMode read_msaa_setting(const toml::table &root)
{
    auto lookup = [&](const char *name) -> const toml::node * {
        if (const auto *t = root.get_as<toml::table>("settings")) {
            if (const auto *n = t->get(name))
                return n;
        }
        if (const auto *t = root.get_as<toml::table>("game")) {
            if (const auto *n = t->get(name))
                return n;
        }
        return root.get(name);
    };

    const toml::node *node = lookup("msaa");
    if (!node)
        return MsaaMode::Auto;

    auto text = node->value<std::string>();
    if (!text)
        return MsaaMode::Auto;
    if (strcasecmp(text->c_str(), "on") == 0)
        return MsaaMode::On;
    if (strcasecmp(text->c_str(), "off") == 0)
        return MsaaMode::Off;
    if (strcasecmp(text->c_str(), "auto") != 0)
        fprintf(stderr, "v2n.toml: settings.msaa = \"%s\" is not auto, on or off; using auto\n",
                text->c_str());

    return MsaaMode::Auto;
}

/* [settings] overlay = "modern" | "simple" | "none" | "stats". */
OverlayMode read_overlay_setting(const toml::table &root)
{
    auto lookup = [&](const char *name) -> const toml::node * {
        if (const auto *t = root.get_as<toml::table>("settings")) {
            if (const auto *n = t->get(name))
                return n;
        }
        if (const auto *t = root.get_as<toml::table>("game")) {
            if (const auto *n = t->get(name))
                return n;
        }
        return root.get(name);
    };

    const toml::node *node = lookup("overlay");
    if (node) {
        auto text = node->value<std::string>();
        if (text) {
            if (strcasecmp(text->c_str(), "modern") == 0)
                return OverlayMode::Modern;
            if (strcasecmp(text->c_str(), "simple") == 0)
                return OverlayMode::Simple;
            if (strcasecmp(text->c_str(), "none") == 0)
                return OverlayMode::None;
            if (strcasecmp(text->c_str(), "stats") == 0)
                return OverlayMode::Stats;
            fprintf(stderr,
                    "v2n.toml: settings.overlay = \"%s\" is not modern, simple, none or "
                    "stats; using modern\n",
                    text->c_str());
            return OverlayMode::Modern;
        }
    }

    return OverlayMode::Modern;
}

void append_media_field(const fs::path &game_dir, const toml::node *node,
                        std::vector<fs::path> &dest)
{
    if (!node)
        return;
    if (auto s = node->value<std::string>()) {
        auto matches = resolve_media_glob(game_dir, *s);
        dest.insert(dest.end(), matches.begin(), matches.end());
    } else if (const auto *arr = node->as_array()) {
        for (const auto &elem : *arr) {
            if (auto s = elem.value<std::string>()) {
                auto matches = resolve_media_glob(game_dir, *s);
                dest.insert(dest.end(), matches.begin(), matches.end());
            }
        }
    }
    std::sort(dest.begin(), dest.end());
    dest.erase(std::unique(dest.begin(), dest.end()), dest.end());
}

std::string read_sfo_title(const fs::path &sfo_path)
{
    std::ifstream f(sfo_path, std::ios::binary | std::ios::ate);
    if (!f)
        return {};
    const std::streamoff size = f.tellg();
    if (size < 20 || size > 64 * 1024)
        return {};
    std::vector<uint8_t> buf(static_cast<size_t>(size));
    f.seekg(0);
    if (!f.read(reinterpret_cast<char *>(buf.data()), size))
        return {};

    auto u16le = [&](size_t off) -> uint16_t {
        return static_cast<uint16_t>(buf[off]) | (static_cast<uint16_t>(buf[off + 1]) << 8);
    };
    auto u32le = [&](size_t off) -> uint32_t {
        return static_cast<uint32_t>(buf[off]) | (static_cast<uint32_t>(buf[off + 1]) << 8) |
               (static_cast<uint32_t>(buf[off + 2]) << 16) |
               (static_cast<uint32_t>(buf[off + 3]) << 24);
    };
    if (u32le(0) != 0x46535000u)
        return {};

    const uint32_t keys_offset = u32le(8);
    const uint32_t values_offset = u32le(12);
    const uint32_t count = u32le(16);
    const size_t file_size = static_cast<size_t>(size);
    const size_t max_entries = (file_size - 20) / 16;
    const size_t entries = std::min<size_t>(count, max_entries);
    std::string title, stitle;

    for (size_t i = 0; i < entries; ++i) {
        const size_t e = 20 + i * 16;
        const uint64_t key_off = static_cast<uint64_t>(keys_offset) + u16le(e);
        const uint64_t val_off = static_cast<uint64_t>(values_offset) + u32le(e + 12);
        if (key_off >= file_size || val_off >= file_size)
            continue;
        const size_t key_index = static_cast<size_t>(key_off);
        const size_t val_index = static_cast<size_t>(val_off);
        const char *key = reinterpret_cast<const char *>(&buf[key_index]);
        const size_t key_max = file_size - key_index;
        const size_t val_max = file_size - val_index;
        if (!std::memchr(key, '\0', key_max))
            continue;
        const char *val = reinterpret_cast<const char *>(&buf[val_index]);
        const void *val_nul = std::memchr(val, '\0', val_max);
        const size_t val_len =
            val_nul ? static_cast<const char *>(val_nul) - val : val_max;
        if (std::strcmp(key, "TITLE") == 0 && title.empty())
            title.assign(val, val_len);
        else if (std::strcmp(key, "STITLE") == 0 && stitle.empty())
            stitle.assign(val, val_len);
    }

    std::string chosen = !title.empty() ? std::move(title) : std::move(stitle);
    for (char &c : chosen) {
        if (c == '\n' || c == '\r')
            c = ' ';
    }
    return chosen;
}

void load_metadata(GameEntry &entry)
{
    std::error_code ec;
    const fs::path sce_sys = entry.dir / "sce_sys";
    if (fs::is_directory(sce_sys, ec)) {
        if (auto sfo_title = read_sfo_title(sce_sys / "param.sfo"); !sfo_title.empty())
            entry.name = std::move(sfo_title);
        if (fs::is_regular_file(sce_sys / "icon0.png", ec))
            entry.icon = sce_sys / "icon0.png";
        if (fs::is_regular_file(sce_sys / "pic0.png", ec))
            entry.art = sce_sys / "pic0.png";
        else if (fs::is_regular_file(sce_sys / "livearea" / "contents" / "bg.png", ec))
            entry.art = sce_sys / "livearea" / "contents" / "bg.png";
    }

    const fs::path toml_path = entry.dir / "v2n.toml";
    if (!fs::is_regular_file(toml_path, ec))
        return;

    try {
        const toml::table root = toml::parse_file(toml_path.string());

        if (auto v = read_string_value(find_key(root, "meta", "game", "name")); !v.empty())
            entry.name = std::move(v);
        entry.description = read_string_value(find_key(root, "meta", "game", "description"));
        entry.category = read_string_value(find_key(root, "meta", "game", "category"));
        entry.rating = read_string_value(find_key(root, "meta", "game", "rating"));

        auto pick_single = [&](const char *key, const char *alias) -> fs::path {
            const toml::node *n = find_key(root, "media", "game", key);
            if (!n && alias)
                n = find_key(root, "media", "game", alias);
            if (!n)
                return {};
            if (auto s = n->value<std::string>()) {
                auto matches = resolve_media_glob(entry.dir, *s);
                if (!matches.empty())
                    return matches.front();
            }
            return {};
        };

        if (auto art = pick_single("art", "hero"); !art.empty())
            entry.art = std::move(art);
        if (auto icon = pick_single("icon", "boxart"); !icon.empty())
            entry.icon = std::move(icon);
        append_media_field(entry.dir, find_key(root, "media", "game", "screenshots"),
                           entry.screenshots);
        entry.settings.auto_frame_skip =
            read_bool_setting(root, "auto_frame_skip", "auto_frameskip");
        entry.settings.auto_render_scale =
            read_bool_setting(root, "auto_render_scale", "auto_render_scaling");
        entry.settings.msaa = read_msaa_setting(root);
        entry.settings.overlay = read_overlay_setting(root);
        entry.settings.virtual_pointer =
            read_bool_setting(root, "virtual_pointer", nullptr);
    } catch (const std::exception &err) {
        fprintf(stderr, "Could not parse %s: %s\n", toml_path.string().c_str(), err.what());
    }
}
} // namespace

std::vector<GameEntry> scan_games(const fs::path &games_path)
{
    std::vector<GameEntry> games;
    if (games_path.empty())
        return games;

    std::error_code ec;
    if (!fs::is_directory(games_path, ec))
        return games;

    fs::directory_iterator it(games_path, fs::directory_options::skip_permission_denied, ec), end;
    while (!ec && it != end) {
        std::error_code e;
        const fs::path dir = it->path();
        const std::string title_id = dir.filename().string();
        if (it->is_directory(e) && !title_id.empty() && title_id[0] != '.') {
            const fs::path eboot = dir / "eboot.bin";
            if (fs::is_regular_file(eboot, e)) {
                GameEntry entry;
                entry.title_id = title_id;
                entry.name = title_id;
                entry.dir = dir;
                entry.eboot = eboot;
                load_metadata(entry);
                games.push_back(std::move(entry));
            }
        }
        it.increment(ec);
    }

    std::sort(games.begin(), games.end(), [](const GameEntry &a, const GameEntry &b) {
        const std::string na = to_lower(a.name);
        const std::string nb = to_lower(b.name);
        if (na != nb)
            return na < nb;
        return a.title_id < b.title_id;
    });
    return games;
}

const char *overlay_mode_name(OverlayMode mode)
{
    switch (mode) {
    case OverlayMode::Simple:
        return "simple";
    case OverlayMode::None:
        return "none";
    case OverlayMode::Stats:
        return "stats";
    case OverlayMode::Modern:
    default:
        return "modern";
    }
}

const char *overlay_mode_label(OverlayMode mode)
{
    switch (mode) {
    case OverlayMode::Simple:
        return "Simple";
    case OverlayMode::None:
        return "None";
    case OverlayMode::Stats:
        return "Stats";
    case OverlayMode::Modern:
    default:
        return "Modern";
    }
}

OverlayMode overlay_mode_next(OverlayMode mode, bool forward)
{
    switch (mode) {
    case OverlayMode::Modern:
        return forward ? OverlayMode::Simple : OverlayMode::Stats;
    case OverlayMode::Simple:
        return forward ? OverlayMode::None : OverlayMode::Modern;
    case OverlayMode::None:
        return forward ? OverlayMode::Stats : OverlayMode::Simple;
    case OverlayMode::Stats:
    default:
        return forward ? OverlayMode::Modern : OverlayMode::None;
    }
}

const char *msaa_mode_name(MsaaMode mode)
{
    switch (mode) {
    case MsaaMode::On:
        return "on";
    case MsaaMode::Off:
        return "off";
    case MsaaMode::Auto:
    default:
        return "auto";
    }
}

/* The pill cycles Auto -> On -> Off; `forward` walks that order, backwards
   steps the other way. */
MsaaMode msaa_mode_next(MsaaMode mode, bool forward)
{
    switch (mode) {
    case MsaaMode::Auto:
        return forward ? MsaaMode::On : MsaaMode::Off;
    case MsaaMode::On:
        return forward ? MsaaMode::Off : MsaaMode::Auto;
    case MsaaMode::Off:
    default:
        return forward ? MsaaMode::Auto : MsaaMode::On;
    }
}

bool GameSettings::value_at(int index) const
{
    switch (index) {
    case 0:
        return auto_frame_skip;
    case 1:
        return auto_render_scale;
    case 2:
        /* The MSAA row is a mode, not a switch. */
        return msaa != MsaaMode::Off;
    case 3:
        return overlay != OverlayMode::None;
    case 4:
        return virtual_pointer;
    default:
        return false;
    }
}

bool *GameSettings::field_at(int index)
{
    switch (index) {
    case 0:
        return &auto_frame_skip;
    case 1:
        return &auto_render_scale;
    case 4:
        return &virtual_pointer;
    case 2:
    case 3:
    default:
        return nullptr;
    }
}

bool save_game_settings(const GameEntry &entry, std::string &error_out)
{
    error_out.clear();
    if (entry.dir.empty()) {
        error_out = "Game directory is missing.";
        return false;
    }

    std::error_code ec;
    const fs::path toml_path = entry.dir / "v2n.toml";
    toml::table root;
    if (fs::exists(toml_path, ec)) {
        if (!fs::is_regular_file(toml_path, ec)) {
            error_out = "v2n.toml is not a regular file.";
            return false;
        }
        try {
            root = toml::parse_file(toml_path.string());
        } catch (const std::exception &err) {
            error_out = std::string("Could not parse v2n.toml: ") + err.what();
            return false;
        }
    }

    if (root.contains("settings") && !root["settings"].is_table()) {
        error_out = "v2n.toml: [settings] must be a table.";
        return false;
    }
    if (!root.contains("settings"))
        root.insert_or_assign("settings", toml::table{});

    auto &settings = *root["settings"].as_table();
    settings.insert_or_assign("auto_frame_skip", entry.settings.auto_frame_skip);
    settings.insert_or_assign("auto_render_scale", entry.settings.auto_render_scale);
    settings.insert_or_assign("msaa", msaa_mode_name(entry.settings.msaa));
    settings.insert_or_assign("overlay", overlay_mode_name(entry.settings.overlay));
    settings.insert_or_assign("virtual_pointer", entry.settings.virtual_pointer);
    settings.erase("auto_frameskip");
    settings.erase("auto_render_scaling");

    std::ostringstream oss;
    oss << root << "\n";
    const std::string text = oss.str();

    const fs::path tmp_path = entry.dir / "v2n.toml.tmp";
    {
        std::ofstream out(tmp_path, std::ios::binary | std::ios::trunc);
        if (!out) {
            error_out = "Could not open v2n.toml for writing.";
            return false;
        }
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        out.flush();
        if (!out) {
            error_out = "Could not write v2n.toml.";
            out.close();
            fs::remove(tmp_path, ec);
            return false;
        }
    }

    fs::rename(tmp_path, toml_path, ec);
    if (ec) {
        error_out = "Could not save v2n.toml: " + ec.message();
        std::error_code rm_ec;
        fs::remove(tmp_path, rm_ec);
        return false;
    }
    return true;
}

std::vector<fs::path> gallery_media(const GameEntry &entry)
{
    std::vector<fs::path> out;
    if (!entry.art.empty())
        out.push_back(entry.art);
    for (const auto &shot : entry.screenshots) {
        if (shot != entry.art)
            out.push_back(shot);
    }
    return out;
}
} // namespace launcher
