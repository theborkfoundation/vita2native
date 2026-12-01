#pragma once

#include <SDL.h>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

#include "config.h"
#include "library.h"
#include "nopaystation.h"

namespace launcher
{
namespace fs = std::filesystem;

// Shared catalog/download core (source/download).
using v2n::NpsEntry;
using v2n::filter_nps_entries;
using v2n::format_byte_size;

enum class Screen {
    Home,
    WebUI,
    AllGames,
    Downloader,
    GameInfo,
    GameSettings
};
enum class HomeFocus {
    RecentGames,
    AllGames,
    Downloader,
    WebUI
};
enum class ImportChannel {
    Web,
    Downloader
};
enum class ImportStatus {
    Running,
    Success,
    Failed
};
struct ImportHistoryEntry {
    uint64_t id = 0;
    ImportChannel channel = ImportChannel::Web;
    std::string title;
    std::string status_text;
    ImportStatus status = ImportStatus::Running;
};
enum class GameInfoFocus {
    Play,
    Settings,
    Screenshots
};
enum class DownloadFocus {
    Search,
    Region,
    Refresh,
    List
};
enum class DownloadModal {
    None,
    Confirm,
    Progress
};

struct LaunchRequest {
    fs::path eboot;
    GameSettings settings;
};
enum class ConfirmKind {
    None,
    Quit
};
enum class ToastKind {
    Info,
    Success,
    Warning,
    Error
};
enum class Action {
    Up,
    Down,
    Left,
    Right,
    PageUp,
    PageDown,
    Select,
    Back,
    PadSelect,
    Start
};

inline constexpr const char *kDownloadRegions[] = { "ALL", "US", "EU", "JP", "ASIA", "INT" };
inline constexpr int kDownloadRegionCount =
    static_cast<int>(sizeof(kDownloadRegions) / sizeof(kDownloadRegions[0]));
inline constexpr int kOskRowCount = 5;

inline constexpr Uint32 splash_duration = 1600;
inline constexpr Uint32 focus_duration = 220;
inline constexpr int screen_width = 640;
inline constexpr int screen_height = 480;

// All visible state lives here, so navigation can be exercised without a window.
class ImportWorker;
class CatalogWorker;
class DownloadWorker;
class WebServer;

struct PendingWebImport {
    fs::path pkg;
    fs::path license;
    fs::path upload_dir;
    std::string display_name;
};

struct State {
    State(Config config, std::string error);
    ~State();
    State(const State &) = delete;
    State &operator=(const State &) = delete;
    Config config;
    std::string config_error;
    std::vector<GameEntry> games;
    int games_revision = 0;
    bool running = true;
    ConfirmKind confirm = ConfirmKind::None;
    ConfirmKind previous_confirm = ConfirmKind::None;
    Screen screen = Screen::Home;
    Screen info_return_screen = Screen::Home;
    HomeFocus home_focus = HomeFocus::RecentGames;
    HomeFocus previous_home_focus = HomeFocus::RecentGames;
    GameInfoFocus info_focus = GameInfoFocus::Play;
    int selected = 0;
    int all_focus = 0;
    int info_game = 0;
    int screenshot_index = 0;
    int game_settings_focus = 0;
    int settings_revision = 0;
    static constexpr int game_setting_count = GameSettings::count;

    std::vector<NpsEntry> catalog;
    std::vector<size_t> filtered_catalog;
    int catalog_revision = 0;
    int catalog_filter_revision = 0;
    bool catalog_loaded = false;
    bool catalog_loading = false;
    std::string catalog_error;
    std::string dl_query;
    int dl_region_index = 0;
    DownloadFocus dl_focus = DownloadFocus::List;
    int dl_selected = 0;
    bool dl_osk_open = false;
    int dl_osk_row = 1;
    int dl_osk_col = 0;
    DownloadModal dl_modal = DownloadModal::None;
    std::optional<NpsEntry> dl_target;
    std::string dl_status_text;
    float dl_progress = -1.0f;
    bool dl_cancelling = false;
    int dl_progress_revision = 0;
    int previous = 0;
    int direction = 0;
    float motion_from = 0.0f;
    Uint32 motion_start = 0;
    Uint32 focus_start = 0;
    Uint32 confirm_start = 0;
    Uint32 screen_start = SDL_GetTicks() + splash_duration;
    static constexpr Uint32 motion_duration = 260;
    static constexpr Uint32 confirm_duration = 200;
    static constexpr Uint32 entrance_duration = 600;
    static constexpr Uint32 toast_duration = 2600;
    static constexpr Uint32 toast_anim_duration = 180;
    bool moving = false;
    fs::path stage;
    fs::path upload_cleanup_dir;
    std::vector<ImportHistoryEntry> import_history;
    int import_history_revision = 0;
    uint64_t next_import_id = 1;
    uint64_t active_import_id = 0;
    std::string message;
    std::string toast;
    std::optional<LaunchRequest> launch_request;
    ToastKind toast_kind = ToastKind::Info;
    Uint32 toast_start = 0;
    Uint32 toast_hide_start = 0;
    std::unique_ptr<ImportWorker> worker;
    std::unique_ptr<CatalogWorker> catalog_worker;
    std::unique_ptr<DownloadWorker> dl_worker;
    std::unique_ptr<WebServer> web_server;
    mutable std::mutex web_mutex;
    std::optional<PendingWebImport> pending_web_import;
    bool pending_games_refresh = false;
    Uint32 start = SDL_GetTicks();

    int recent_count() const;
    bool is_game_installed(const std::string &title_id) const;
    void refresh_games();
    void change_screen(Screen next);
    void open_game_info(int index, Screen return_to);
    void open_game_settings();
    void set_game_setting(int index, std::optional<bool> value);
    void open_downloader();
    void start_catalog_load(bool force_refresh);
    void rebuild_catalog_filter();
    void start_download_install(const NpsEntry &entry);
    void request_download_cancel();
    void set_home_focus(HomeFocus next);
    void set_confirm(ConfirmKind next);
    void show_toast(std::string text, ToastKind kind = ToastKind::Info);
    void move_game(int step);
    float motion_offset(Uint32 now) const;
    void update_motion();
    void update_toast();
    bool animating() const;
    bool import_running() const { return worker != nullptr || dl_worker != nullptr; }
    bool text_input_active() const
    {
        return config_error.empty() && confirm == ConfirmKind::None &&
               screen == Screen::Downloader && dl_modal == DownloadModal::None &&
               (dl_focus == DownloadFocus::Search || dl_osk_open);
    }
    void text_input(const char *utf8);
    void text_backspace();
    bool web_server_running() const;
    std::string web_server_url() const;
    void toggle_web_server();
    void stop_web_server();
    void poll();
    void action(Action action);

    // Values that can change the non-animated frame. The SDL loop can sleep
    // between events without repeatedly rendering on software-backed devices.
    auto visible_state() const
    {
        return std::make_tuple(games_revision, settings_revision, catalog_revision,
                               catalog_filter_revision, dl_progress_revision, screen, home_focus,
                               all_focus, info_focus, info_game, screenshot_index,
                               game_settings_focus, dl_focus, dl_selected, dl_region_index,
                               dl_osk_open, dl_osk_row, dl_osk_col, dl_modal, dl_query,
                               catalog_loading, catalog_error, dl_cancelling, selected, confirm,
                               message, toast, toast_kind, toast_hide_start != 0,
                               import_running(), web_server_running(), web_server_url());
    }

  private:
    void begin_import(const fs::path &pkg_path, const fs::path &lic_path, ImportChannel channel,
                      std::string display_name, fs::path cleanup_dir = {});
    std::string web_status_json() const;
    std::string web_games_json() const;
    void handle_home(Action action);
    void handle_all_games(Action action);
    void handle_web_ui(Action action);
    void handle_downloader(Action action);
    void handle_osk(Action action);
    void handle_game_info(Action action);
    void handle_game_settings(Action action);
};
} // namespace launcher
