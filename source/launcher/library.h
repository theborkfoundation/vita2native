#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace launcher
{
struct GameSettings {
    bool auto_frame_skip = false;
    bool auto_render_scale = false;
    /* Off by default, like the other switches: multisampling is what the
       hardware does, and only fill-rate bound scenes on a small GPU want it
       gone. */
    bool disable_msaa = false;

    /* The settings screen edits these by index, and the rows, the saved keys
       and the launch flags have to stay in the same order. */
    static constexpr int count = 3;

    bool value_at(int index) const;
    bool *field_at(int index);
};

struct GameEntry {
    std::string title_id;
    std::string name;
    std::string description;
    std::string category;
    std::string rating;
    GameSettings settings;
    std::filesystem::path dir;
    std::filesystem::path eboot;
    std::filesystem::path art;
    std::filesystem::path icon;
    std::vector<std::filesystem::path> screenshots;
};

inline constexpr int recent_game_limit = 8;

// Scans <games_path>/*/eboot.bin and loads optional companion v2n.toml metadata.
std::vector<GameEntry> scan_games(const std::filesystem::path &games_path);

// Persists per-game settings into <entry.dir>/v2n.toml under [settings].
bool save_game_settings(const GameEntry &entry, std::string &error_out);

// Returns hero art (when present) followed by screenshots, deduplicated.
std::vector<std::filesystem::path> gallery_media(const GameEntry &entry);
} // namespace launcher
