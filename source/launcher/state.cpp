#include <algorithm>
#include <cctype>
#include <unistd.h>

#include "state.h"

namespace launcher
{
int State::recent_count() const
{
    return std::min<int>(static_cast<int>(games.size()), recent_game_limit);
}

bool State::is_game_installed(const std::string &title_id) const
{
    return std::any_of(games.begin(), games.end(),
                       [&](const GameEntry &g) { return g.title_id == title_id; });
}

void State::refresh_games()
{
    games = scan_games(config.games_path);
    ++games_revision;
    const int n = static_cast<int>(games.size());
    const int rc = recent_count();
    if (rc == 0) {
        selected = 0;
        previous = 0;
        moving = false;
        motion_from = 0.0f;
        if (home_focus == HomeFocus::RecentGames) {
            home_focus = HomeFocus::WebUI;
            previous_home_focus = HomeFocus::WebUI;
        }
    } else {
        selected = std::clamp(selected, 0, rc - 1);
        previous = std::clamp(previous, 0, rc - 1);
    }
    if (n == 0) {
        all_focus = 0;
        info_game = 0;
    } else {
        all_focus = std::clamp(all_focus, 0, n - 1);
        info_game = std::clamp(info_game, 0, n - 1);
    }
}

void State::change_screen(Screen next)
{
    if (next != Screen::WebUI)
        stop_web_server();
    screen = next;
    message.clear();
    screen_start = SDL_GetTicks();
}

void State::open_game_info(int index, Screen return_to)
{
    if (index < 0 || index >= static_cast<int>(games.size()))
        return;
    moving = false;
    motion_from = 0.0f;
    info_game = index;
    info_return_screen = return_to;
    info_focus = GameInfoFocus::Play;
    screenshot_index = 0;
    change_screen(Screen::GameInfo);
}

void State::open_game_settings()
{
    if (info_game < 0 || info_game >= static_cast<int>(games.size()))
        return;
    game_settings_focus = 0;
    change_screen(Screen::GameSettings);
}

void State::open_downloader()
{
    dl_osk_open = false;
    dl_modal = DownloadModal::None;
    dl_focus = filtered_catalog.empty() ? DownloadFocus::Search : DownloadFocus::List;
    change_screen(Screen::Downloader);
    if (!catalog_loaded && !catalog_loading)
        start_catalog_load(false);
}

void State::rebuild_catalog_filter()
{
    const std::string region =
        (dl_region_index >= 0 && dl_region_index < kDownloadRegionCount)
            ? kDownloadRegions[dl_region_index]
            : "ALL";
    filtered_catalog = filter_nps_entries(catalog, region, dl_query);
    if (filtered_catalog.empty()) {
        dl_selected = 0;
    } else {
        dl_selected = std::clamp(dl_selected, 0, static_cast<int>(filtered_catalog.size()) - 1);
    }
    ++catalog_filter_revision;
}

void State::text_input(const char *utf8)
{
    if (!utf8 || !utf8[0] || !text_input_active())
        return;
    bool changed = false;
    for (const unsigned char *p = reinterpret_cast<const unsigned char *>(utf8); *p != '\0'; ++p) {
        if (*p < 0x20 || *p == 0x7f)
            continue;
        if (dl_query.size() >= 64)
            break;
        dl_query.push_back(static_cast<char>(*p));
        changed = true;
    }
    if (changed) {
        dl_selected = 0;
        rebuild_catalog_filter();
    }
}

void State::text_backspace()
{
    if (!text_input_active() || dl_query.empty())
        return;
    while (!dl_query.empty() && (static_cast<unsigned char>(dl_query.back()) & 0xC0) == 0x80)
        dl_query.pop_back();
    if (!dl_query.empty())
        dl_query.pop_back();
    dl_selected = 0;
    rebuild_catalog_filter();
}

void State::set_game_setting(int index, std::optional<bool> value)
{
    if (info_game < 0 || info_game >= static_cast<int>(games.size()))
        return;
    auto &game = games[info_game];
    std::string err;

    /* The MSAA row is a mode pill: Select and Right step forward, Left steps
       back, and the value is saved either way. */
    if (index == 2) {
        const MsaaMode prev = game.settings.msaa;
        const MsaaMode next = msaa_mode_next(prev, value.value_or(true));

        if (next == prev)
            return;
        game.settings.msaa = next;
        if (!save_game_settings(game, err)) {
            game.settings.msaa = prev;
            show_toast(err.empty() ? "Could not save game settings." : err, ToastKind::Error);
            return;
        }
        ++settings_revision;
        return;
    }

    bool *field = game.settings.field_at(index);
    if (!field)
        return;

    const bool next = value.has_value() ? *value : !*field;
    if (next == *field)
        return;

    const bool prev = *field;
    *field = next;
    if (!save_game_settings(game, err)) {
        *field = prev;
        show_toast(err.empty() ? "Could not save game settings." : err, ToastKind::Error);
        return;
    }
    ++settings_revision;
}

void State::set_home_focus(HomeFocus next)
{
    if (home_focus != next) {
        previous_home_focus = home_focus;
        home_focus = next;
        focus_start = SDL_GetTicks();
    }
}

void State::set_confirm(ConfirmKind next)
{
    if (confirm != next) {
        previous_confirm = confirm;
        confirm = next;
        confirm_start = SDL_GetTicks();
    }
}

void State::show_toast(std::string text, ToastKind kind)
{
    toast = std::move(text);
    toast_kind = kind;
    toast_start = SDL_GetTicks();
    toast_hide_start = 0;
}

float State::motion_offset(Uint32 now) const
{
    if (!moving)
        return 0.0f;
    float t = std::clamp(
        static_cast<float>(now - motion_start) / static_cast<float>(motion_duration), 0.0f, 1.0f);
    const float inv = 1.0f - t;
    const float ease = 1.0f - inv * inv * inv;
    return motion_from * (1.0f - ease);
}

void State::move_game(int step)
{
    const int rc = recent_count();
    if (rc <= 1)
        return;
    const Uint32 now = SDL_GetTicks();
    const float current = motion_offset(now);
    previous = selected;
    selected = (selected + step + rc) % rc;
    direction = step;
    if (rc == 2 && current * step >= 0.0f)
        motion_from = static_cast<float>(step);
    else
        motion_from = std::clamp(current + static_cast<float>(step), -3.5f, 3.5f);
    motion_start = now;
    moving = true;
}

void State::update_motion()
{
    if (moving && SDL_GetTicks() - motion_start >= motion_duration) {
        moving = false;
        motion_from = 0.0f;
    }
}

void State::update_toast()
{
    if (toast.empty())
        return;
    const Uint32 now = SDL_GetTicks();
    if (toast_hide_start == 0) {
        if (now - toast_start >= toast_duration)
            toast_hide_start = now;
    } else if (now - toast_hide_start >= toast_anim_duration) {
        toast.clear();
        toast_start = 0;
        toast_hide_start = 0;
    }
}

bool State::animating() const
{
    Uint32 now = SDL_GetTicks();
    const bool toast_anim =
        !toast.empty() && ((now - toast_start < toast_anim_duration) ||
                           (toast_hide_start != 0 && now - toast_hide_start < toast_anim_duration));
    return moving || toast_anim ||
           (now - start >= splash_duration && now - screen_start < entrance_duration) ||
           (focus_start && now - focus_start < focus_duration) ||
           (confirm_start && now - confirm_start < confirm_duration);
}

void State::handle_home(Action action)
{
    const int rc = recent_count();
    if (action == Action::Up && home_focus != HomeFocus::RecentGames && rc > 0) {
        set_home_focus(HomeFocus::RecentGames);
    } else if (action == Action::Down && home_focus == HomeFocus::RecentGames) {
        set_home_focus(HomeFocus::AllGames);
    } else if (home_focus == HomeFocus::RecentGames &&
               (action == Action::Left || action == Action::Right)) {
        move_game(action == Action::Left ? -1 : 1);
    } else if (home_focus != HomeFocus::RecentGames && action == Action::Left) {
        if (home_focus == HomeFocus::WebUI)
            set_home_focus(HomeFocus::Downloader);
        else if (home_focus == HomeFocus::Downloader)
            set_home_focus(HomeFocus::AllGames);
    } else if (home_focus != HomeFocus::RecentGames && action == Action::Right) {
        if (home_focus == HomeFocus::AllGames)
            set_home_focus(HomeFocus::Downloader);
        else if (home_focus == HomeFocus::Downloader)
            set_home_focus(HomeFocus::WebUI);
    } else if (action == Action::Select) {
        if (home_focus == HomeFocus::AllGames) {
            moving = false;
            motion_from = 0.0f;
            all_focus = games.empty() ? 0 : std::clamp(selected, 0, static_cast<int>(games.size()) - 1);
            change_screen(Screen::AllGames);
        } else if (home_focus == HomeFocus::Downloader) {
            moving = false;
            motion_from = 0.0f;
            open_downloader();
        } else if (home_focus == HomeFocus::WebUI) {
            moving = false;
            motion_from = 0.0f;
            change_screen(Screen::WebUI);
        } else if (rc > 0) {
            open_game_info(selected, Screen::Home);
        }
    }
}

void State::handle_all_games(Action action)
{
    const int count = static_cast<int>(games.size());
    if (count == 0)
        return;
    constexpr int columns = 2;
    if (action == Action::Left && all_focus % columns == 1)
        --all_focus;
    else if (action == Action::Right && all_focus % columns == 0 && all_focus + 1 < count)
        ++all_focus;
    else if (action == Action::Up && all_focus >= columns)
        all_focus -= columns;
    else if (action == Action::Down) {
        if (all_focus + columns < count)
            all_focus += columns;
        else if (all_focus / columns < (count - 1) / columns)
            all_focus = count - 1;
    } else if (action == Action::Select) {
        if (all_focus < recent_count())
            selected = all_focus;
        open_game_info(all_focus, Screen::AllGames);
    }
}

void State::handle_web_ui(Action action)
{
    if (action == Action::Select)
        toggle_web_server();
}

void State::handle_osk(Action action)
{
    static constexpr const char *kRowKeys[4] = {
        "1234567890",
        "qwertyuiop",
        "asdfghjkl-",
        "zxcvbnm.:_",
    };
    const int row_len = dl_osk_row == 4 ? 4 : 10;

    auto clear_query = [&] {
        if (!dl_query.empty()) {
            dl_query.clear();
            dl_selected = 0;
            rebuild_catalog_filter();
        }
    };
    auto finish_osk = [&] {
        dl_osk_open = false;
        dl_focus = filtered_catalog.empty() ? DownloadFocus::Search : DownloadFocus::List;
    };

    if (action == Action::PadSelect) {
        clear_query();
    } else if (action == Action::Start) {
        finish_osk();
    } else if (action == Action::Left) {
        dl_osk_col = (dl_osk_col + row_len - 1) % row_len;
    } else if (action == Action::Right) {
        dl_osk_col = (dl_osk_col + 1) % row_len;
    } else if (action == Action::Up) {
        if (dl_osk_row == 4) {
            static constexpr int kMapUp[4] = { 1, 4, 7, 9 };
            dl_osk_col = kMapUp[std::clamp(dl_osk_col, 0, 3)];
            dl_osk_row = 3;
        } else if (dl_osk_row > 0) {
            --dl_osk_row;
        }
    } else if (action == Action::Down) {
        if (dl_osk_row < 3) {
            ++dl_osk_row;
        } else if (dl_osk_row == 3) {
            if (dl_osk_col <= 3)
                dl_osk_col = 0;
            else if (dl_osk_col <= 5)
                dl_osk_col = 1;
            else if (dl_osk_col <= 7)
                dl_osk_col = 2;
            else
                dl_osk_col = 3;
            dl_osk_row = 4;
        }
    } else if (action == Action::Select) {
        if (dl_osk_row < 4) {
            char buf[2] = { kRowKeys[dl_osk_row][std::clamp(dl_osk_col, 0, 9)], '\0' };
            text_input(buf);
        } else if (dl_osk_col == 0) {
            text_input(" ");
        } else if (dl_osk_col == 1) {
            text_backspace();
        } else if (dl_osk_col == 2) {
            clear_query();
        } else {
            finish_osk();
        }
    }
}

void State::handle_downloader(Action action)
{
    if (dl_modal == DownloadModal::Progress)
        return;

    if (dl_modal == DownloadModal::Confirm) {
        if (action == Action::Select && dl_target.has_value())
            start_download_install(*dl_target);
        return;
    }

    if (dl_osk_open) {
        handle_osk(action);
        return;
    }

    const int count = static_cast<int>(filtered_catalog.size());
    if (dl_focus != DownloadFocus::List) {
        if (action == Action::Left) {
            if (dl_focus == DownloadFocus::Refresh)
                dl_focus = DownloadFocus::Region;
            else if (dl_focus == DownloadFocus::Region)
                dl_focus = DownloadFocus::Search;
        } else if (action == Action::Right) {
            if (dl_focus == DownloadFocus::Search)
                dl_focus = DownloadFocus::Region;
            else if (dl_focus == DownloadFocus::Region)
                dl_focus = DownloadFocus::Refresh;
        } else if (action == Action::Down && count > 0) {
            dl_focus = DownloadFocus::List;
        } else if (action == Action::Select) {
            if (dl_focus == DownloadFocus::Search) {
                dl_osk_open = true;
                dl_osk_row = 1;
                dl_osk_col = 0;
            } else if (dl_focus == DownloadFocus::Region) {
                dl_region_index = (dl_region_index + 1) % kDownloadRegionCount;
                dl_selected = 0;
                rebuild_catalog_filter();
            } else if (dl_focus == DownloadFocus::Refresh) {
                start_catalog_load(true);
            }
        }
        return;
    }

    if (action == Action::Up) {
        if (dl_selected > 0)
            --dl_selected;
        else
            dl_focus = DownloadFocus::Search;
    } else if (action == Action::Down) {
        if (dl_selected + 1 < count)
            ++dl_selected;
    } else if ((action == Action::Left || action == Action::PageUp) && count > 0) {
        const int step = action == Action::PageUp ? 10 : 5;
        dl_selected = std::max(0, dl_selected - step);
    } else if ((action == Action::Right || action == Action::PageDown) && count > 0) {
        const int step = action == Action::PageDown ? 10 : 5;
        dl_selected = std::min(count - 1, dl_selected + step);
    } else if (action == Action::Select && dl_selected >= 0 && dl_selected < count) {
        const auto &entry = catalog[filtered_catalog[dl_selected]];
        if (is_game_installed(entry.title_id)) {
            show_toast(entry.title_id + " is already installed.", ToastKind::Info);
            return;
        }
        if (import_running()) {
            show_toast("Another import is running; please wait.", ToastKind::Warning);
            return;
        }
        dl_target = entry;
        dl_modal = DownloadModal::Confirm;
    }
}

void State::handle_game_info(Action action)
{
    if (info_game < 0 || info_game >= static_cast<int>(games.size()))
        return;
    const auto &game = games[info_game];
    const int shot_count = static_cast<int>(gallery_media(game).size());

    if (action == Action::Up) {
        if (info_focus == GameInfoFocus::Screenshots)
            info_focus = GameInfoFocus::Play;
    } else if (action == Action::Down && shot_count > 0) {
        info_focus = GameInfoFocus::Screenshots;
    } else if (action == Action::Left) {
        if (info_focus == GameInfoFocus::Settings)
            info_focus = GameInfoFocus::Play;
        else if (info_focus == GameInfoFocus::Screenshots && shot_count > 0)
            screenshot_index = std::max(0, screenshot_index - 1);
    } else if (action == Action::Right) {
        if (info_focus == GameInfoFocus::Play)
            info_focus = GameInfoFocus::Settings;
        else if (info_focus == GameInfoFocus::Screenshots && shot_count > 0)
            screenshot_index = std::min(shot_count - 1, screenshot_index + 1);
    } else if (action == Action::Select && info_focus == GameInfoFocus::Settings) {
        open_game_settings();
    } else if (action == Action::Select && info_focus == GameInfoFocus::Play) {
#ifdef __APPLE__
        show_toast("Launching is not supported on macOS.", ToastKind::Info);
#else
        std::error_code ec;
        if (!fs::is_regular_file(config.loader_path, ec) ||
            access(config.loader_path.c_str(), X_OK) != 0) {
            show_toast("Loader not found or not executable.", ToastKind::Error);
            return;
        }
        if (!fs::is_regular_file(game.eboot, ec)) {
            show_toast("Could not find eboot.bin.", ToastKind::Error);
            return;
        }
        launch_request = LaunchRequest{ game.eboot, game.settings };
        running = false;
#endif
    }
}

void State::handle_game_settings(Action action)
{
    if (action == Action::Up) {
        game_settings_focus = std::max(0, game_settings_focus - 1);
    } else if (action == Action::Down) {
        game_settings_focus = std::min(game_setting_count - 1, game_settings_focus + 1);
    } else if (action == Action::Left) {
        set_game_setting(game_settings_focus, false);
    } else if (action == Action::Right) {
        set_game_setting(game_settings_focus, true);
    } else if (action == Action::Select) {
        set_game_setting(game_settings_focus, std::nullopt);
    }
}

void State::action(Action action)
{
    if (!config_error.empty()) {
        if (action == Action::Back || action == Action::Select)
            running = false;
        return;
    }
    if (dl_worker) {
        if (action == Action::Back)
            request_download_cancel();
        return;
    }
    if (import_running()) {
        if (action == Action::Back)
            show_toast("Import is running; please wait.", ToastKind::Warning);
        return;
    }
    if (confirm != ConfirmKind::None) {
        if (action == Action::Select) {
            if (confirm == ConfirmKind::Quit)
                running = false;
            set_confirm(ConfirmKind::None);
        } else if (action == Action::Back) {
            set_confirm(ConfirmKind::None);
        }
        return;
    }
    if (action == Action::Back) {
        if (screen == Screen::Home) {
            set_confirm(ConfirmKind::Quit);
        } else if (screen == Screen::Downloader) {
            if (dl_modal == DownloadModal::Confirm) {
                dl_modal = DownloadModal::None;
                dl_target.reset();
            } else if (dl_osk_open) {
                dl_osk_open = false;
            } else {
                change_screen(Screen::Home);
                home_focus = HomeFocus::Downloader;
                previous_home_focus = HomeFocus::Downloader;
                focus_start = 0;
            }
        } else if (screen == Screen::GameSettings) {
            info_focus = GameInfoFocus::Settings;
            change_screen(Screen::GameInfo);
        } else if (screen == Screen::GameInfo) {
            change_screen(info_return_screen);
            if (info_return_screen == Screen::Home) {
                home_focus = recent_count() > 0 ? HomeFocus::RecentGames : HomeFocus::AllGames;
                previous_home_focus = home_focus;
                focus_start = 0;
            }
        } else {
            Screen from = screen;
            change_screen(Screen::Home);
            home_focus = from == Screen::AllGames ? HomeFocus::AllGames : HomeFocus::WebUI;
            previous_home_focus = home_focus;
            focus_start = 0;
        }
        return;
    }
    switch (screen) {
    case Screen::Home:
        handle_home(action);
        break;
    case Screen::AllGames:
        handle_all_games(action);
        break;
    case Screen::WebUI:
        handle_web_ui(action);
        break;
    case Screen::Downloader:
        handle_downloader(action);
        break;
    case Screen::GameInfo:
        handle_game_info(action);
        break;
    case Screen::GameSettings:
        handle_game_settings(action);
        break;
    }
}
} // namespace launcher
