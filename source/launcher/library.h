#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace launcher
{
/* Multisampling is not a switch: the loader has a default per GPU, and a game
   may want to override it either way, so the setting is a mode. */
enum class MsaaMode {
    Auto, /* the loader decides from the renderer */
    On,   /* what the guest asked for, whatever the GPU */
    Off,  /* no multisampled framebuffer */
};

const char *msaa_mode_name(MsaaMode mode);
MsaaMode msaa_mode_next(MsaaMode mode, bool forward);

/* The bottom presentation overlay is a mode like MSAA: let each game choose
   the loader variant, cycling through them in the settings row. */
enum class OverlayMode {
    Modern, /* title artwork banner (loader default) */
    Simple, /* embedded border artwork */
    None,   /* black bars */
    Stats,  /* performance stats banner */
};

const char *overlay_mode_name(OverlayMode mode);
const char *overlay_mode_label(OverlayMode mode);
OverlayMode overlay_mode_next(OverlayMode mode, bool forward);

struct GameSettings {
    bool auto_frame_skip = false;
    bool auto_render_scale = false;
    MsaaMode msaa = MsaaMode::Auto;
    OverlayMode overlay = OverlayMode::Modern;
    bool virtual_pointer = false;

    /* The settings screen edits these by index, and the rows, the saved keys
       and the launch flags have to stay in the same order. */
    static constexpr int count = 5;

    /* Indices 0, 1 and 4 are switches; 2 and 3 are modes. */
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
