#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "../library.h"
#include "nopaystation.h"

namespace launcher::next
{
/*
 * Prototype application model for the rebuilt launcher screens.
 *
 * It owns only navigation, data and the background services. The presenter
 * in app/ui.cpp reads it, and the host loop in app/main.cpp feeds it keys.
 */
enum class Screen {
    Home = 0,
    Download = 1,
    Options = 2,
};

enum class Modal {
    None,
    GameMenu,
    Quit,
    DeleteGame,
    About,
    Downloading,
    Settings,
};

enum class Key {
    Up,
    Down,
    Left,
    Right,
    Accept,
    Back,
    Context,
    PageUp,
    PageDown,
    Start,
};

enum class DownloadFocus {
    Search,
    Region,
    Sync,
    List,
};

struct Game {
    std::string title_id;
    std::string name;
    std::string meta;
    std::filesystem::path dir;
    std::filesystem::path icon_path;
    std::filesystem::path eboot;
    GameSettings settings;
    int demo_art = -1;
};

struct LaunchRequest {
    std::filesystem::path eboot;
    GameSettings settings;
};

struct CatalogItem {
    enum class State {
        Available,
        Installing,
        Installed,
    };

    std::string title_id;
    std::string region;
    std::string name;
    std::string size;
    uint64_t size_bytes = 0;
    int demo_art = -1;
    size_t source = 0;
    State state = State::Available;
    float progress = 0.0f;
};

inline constexpr int home_visible_rows = 4;
inline constexpr int download_visible_rows = 5;

class DownloadService;
class WebService;

class Model
{
  public:
    Model();
    ~Model();
    Model(const Model &) = delete;
    Model &operator=(const Model &) = delete;
    Model(Model &&) noexcept;
    Model &operator=(Model &&) noexcept;

    void load_demo();
    void load_games(const std::filesystem::path &games_dir);
    void enable_services(const std::filesystem::path &games_path,
                         const std::filesystem::path &storage_path);
    void start_catalog_load(bool force_refresh);

    void update(uint32_t now);
    void handle(Key key, uint32_t now);
    void text_input(const char *utf8);
    void text_backspace();

    bool busy(uint32_t now) const;
    bool text_input_active() const;
    const Game *game_at(int row) const;
    const CatalogItem *catalog_at(int row) const;
    const char *region() const;

    std::vector<Game> games;
    uint64_t games_revision = 1;
    int home_index = 0;
    int home_scroll = 0;

    std::vector<CatalogItem> catalog;
    std::vector<size_t> filtered;
    uint64_t catalog_revision = 1;
    int region_index = 0;
    int download_index = 0;
    int download_scroll = 0;
    DownloadFocus download_focus = DownloadFocus::List;
    std::string download_query;
    bool search_keyboard_open = false;
    int osk_row = 1;
    int osk_col = 0;
    uint32_t keyboard_at = 0;
    bool catalog_loading = false;
    bool catalog_loaded = false;
    std::string catalog_error;
    std::vector<v2n::NpsEntry> nps_catalog;
    std::unique_ptr<DownloadService> downloads;
    std::unique_ptr<WebService> web;

    bool web_ui = false;
    std::string web_url;
    int options_index = 0;

    Screen screen = Screen::Home;
    Modal modal = Modal::None;
    int menu_game = 0;
    int menu_focus = 0;
    int settings_game = 0;
    int settings_focus = 0;
    int confirm_focus = 0;

    bool splash = false;
    uint32_t started_at = 0;
    uint32_t entered_at = 0;
    uint32_t modal_at = 0;

    std::string toast;
    uint32_t toast_at = 0;

    bool quit_requested = false;
    uint64_t revision = 1;
    int download_game = -1;
    float download_progress = 0.0f;
    bool download_done = false;
    bool download_failed = false;
    bool download_cancelling = false;
    bool download_cancelled = false;
    std::string download_status;
    std::string download_error;
    std::optional<LaunchRequest> launch_request;

    void touch() { ++revision; }
    void rebuild_filter();

  private:
    void move_home(int step);
    void move_download(int step);
    void select_screen(int step, uint32_t now);
    void open_game_menu(uint32_t now);
    void open_settings();
    void move_settings(int step);
    void set_setting(std::optional<bool> value);
    void delete_current_game(uint32_t now);
    void toggle_web_server(uint32_t now);
    void open_search_keyboard(uint32_t now);
    void close_search_keyboard();
    void handle_search_keyboard(Key key, uint32_t now);
    void activate_osk_key();
    void begin_install();
    void poll_downloads();
    bool is_game_installed(const std::string &title_id) const;
    void show_toast(std::string text, uint32_t now);
    std::filesystem::path games_path_;
    std::filesystem::path storage_path_;
    uint32_t last_update = 0;
};
} // namespace launcher::next
