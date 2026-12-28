#include "model.h"

#include "../library.h"
#include "download_service.h"
#include "web_service.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>

namespace launcher::next
{
namespace
{
constexpr const char *kRegions[] = { "ALL", "US", "EU", "JP" };
constexpr int kRegionCount = static_cast<int>(sizeof(kRegions) / sizeof(kRegions[0]));
constexpr uint32_t kSplashDuration = 2400;
constexpr uint32_t kToastDuration = 2800;
constexpr uint32_t kEnterDuration = 180;
constexpr uint32_t kModalDuration = 160;
constexpr uint32_t kInstallDuration = 7000;

std::string format_size(uint64_t bytes)
{
    char buffer[32];
    if (bytes >= 1024ull * 1024ull * 1024ull)
        std::snprintf(buffer, sizeof(buffer), "%.1f GB",
                      static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0));
    else
        std::snprintf(buffer, sizeof(buffer), "%.0f MB",
                      static_cast<double>(bytes) / (1024.0 * 1024.0));
    return buffer;
}

bool contains_ci(const std::string &text, const std::string &query)
{
    if (query.empty())
        return true;
    auto lower = [](unsigned char c) { return static_cast<char>(std::tolower(c)); };
    std::string haystack;
    haystack.reserve(text.size());
    std::transform(text.begin(), text.end(), std::back_inserter(haystack), lower);
    std::string needle;
    needle.reserve(query.size());
    std::transform(query.begin(), query.end(), std::back_inserter(needle), lower);
    return haystack.find(needle) != std::string::npos;
}

struct DemoGame {
    const char *id;
    const char *name;
    uint64_t bytes;
    int art;
};

constexpr DemoGame kDemoGames[] = {
    { "PCSB00330", "Stardust Drift", 1449551462ull, 0 },
    { "PCSA00052", "Lantern Fox", 1090519040ull, 1 },
    { "PCSA00029", "Neon Apex", 1120000000ull, 2 },
    { "PCSE01177", "Clockwork Harbor", 512000000ull, 3 },
    { "PCSE01041", "Harbor Lights", 986000000ull, -1 },
    { "PCSB00700", "Paper Moon", 214000000ull, -1 },
};

struct DemoCatalog {
    const char *id;
    const char *region;
    const char *name;
    uint64_t bytes;
    int art;
};

constexpr DemoCatalog kDemoCatalog[] = {
    { "PCSA00001", "US", "Crimson Meridian", 1513881600ull, -1 },
    { "PCSA00029", "EU", "Neon Apex", 1120000000ull, 2 },
    { "PCSB00041", "EU", "Stardust Drift", 1449551462ull, 0 },
    { "PCSE01177", "US", "Clockwork Harbor", 512000000ull, 3 },
    { "PCSA00003", "US", "Echo Bloom", 1015856544ull, -1 },
    { "PCSG00312", "JP", "Starfall Rally", 229297056ull, -1 },
    { "PCSB00560", "EU", "Moss & Machine", 368000000ull, -1 },
    { "PCSA00052", "US", "Lantern Fox", 1090519040ull, 1 },
};
} // namespace

Model::Model() = default;
Model::~Model() = default;
Model::Model(Model &&) noexcept = default;
Model &Model::operator=(Model &&) noexcept = default;

void Model::load_demo()
{
    games.clear();
    for (const DemoGame &demo : kDemoGames) {
        Game game;
        game.title_id = demo.id;
        game.name = demo.name;
        game.meta = game.title_id + " · " + format_size(demo.bytes);
        game.demo_art = demo.art;
        games.push_back(std::move(game));
    }
    ++games_revision;
    home_index = games.empty() ? 0 : std::min(home_index, static_cast<int>(games.size()) - 1);

    catalog.clear();
    nps_catalog.clear();
    catalog_loading = false;
    catalog_loaded = true;
    catalog_error.clear();
    for (const DemoCatalog &demo : kDemoCatalog) {
        CatalogItem item;
        item.title_id = demo.id;
        item.region = demo.region;
        item.name = demo.name;
        item.size_bytes = demo.bytes;
        item.size = format_size(demo.bytes);
        item.demo_art = demo.art;
        catalog.push_back(std::move(item));
    }
    ++catalog_revision;
    download_query.clear();
    download_index = 0;
    download_scroll = 0;
    download_focus = DownloadFocus::List;
    search_keyboard_open = false;
    download_game = -1;
    download_progress = 0.0f;
    download_done = false;
    download_failed = false;
    download_cancelling = false;
    download_cancelled = false;
    download_status.clear();
    download_error.clear();
    rebuild_filter();
    touch();
}

void Model::load_games(const std::filesystem::path &games_dir)
{
    games_path_ = games_dir;
    games.clear();
    for (const GameEntry &entry : scan_games(games_dir)) {
        Game game;
        game.title_id = entry.title_id;
        game.name = entry.name.empty() ? entry.title_id : entry.name;
        game.meta = entry.title_id;
        if (!entry.category.empty())
            game.meta += " · " + entry.category;
        game.dir = entry.dir;
        game.icon_path = !entry.icon.empty() ? entry.icon : entry.art;
        game.eboot = entry.eboot;
        game.settings = entry.settings;
        games.push_back(std::move(game));
    }
    ++games_revision;
    home_index = 0;
    home_scroll = 0;
    /* Keep catalog badges in sync when titles arrive or disappear through
       the Web UI, a launcher delete or a finished install. */
    bool catalog_changed = false;
    for (CatalogItem &item : catalog) {
        if (item.state == CatalogItem::State::Installing)
            continue;
        const CatalogItem::State next = is_game_installed(item.title_id)
                                            ? CatalogItem::State::Installed
                                            : CatalogItem::State::Available;
        if (item.state != next) {
            item.state = next;
            catalog_changed = true;
        }
    }
    if (catalog_changed)
        ++catalog_revision;
    touch();
}

void Model::enable_services(const std::filesystem::path &games_path,
                            const std::filesystem::path &storage_path)
{
    games_path_ = games_path;
    storage_path_ = storage_path;
    const std::filesystem::path cache_dir =
        storage_path.empty() ? (games_path / ".cache") : (storage_path / "cache");
    downloads = std::make_unique<DownloadService>(games_path, cache_dir / "PSV_GAMES.tsv");
    web = std::make_unique<WebService>(games_path, storage_path);
}

void Model::start_catalog_load(bool force_refresh)
{
    if (!downloads || catalog_loading)
        return;
    catalog_loading = true;
    catalog_error.clear();
    downloads->start_catalog(force_refresh);
    touch();
}

void Model::rebuild_filter()
{
    filtered.clear();
    const std::string want = kRegions[std::clamp(region_index, 0, kRegionCount - 1)];
    for (size_t i = 0; i < catalog.size(); ++i) {
        const CatalogItem &item = catalog[i];
        if (want != "ALL" && item.region != want)
            continue;
        if (!contains_ci(item.name, download_query) &&
            !contains_ci(item.title_id, download_query))
            continue;
        filtered.push_back(i);
    }
    const int count = static_cast<int>(filtered.size());
    download_index = std::clamp(download_index, 0, std::max(0, count - 1));
    if (download_index < download_scroll)
        download_scroll = download_index;
    if (download_index >= download_scroll + download_visible_rows)
        download_scroll = download_index - download_visible_rows + 1;
    download_scroll = std::clamp(download_scroll, 0, std::max(0, count - download_visible_rows));
    ++catalog_revision;
}

const Game *Model::game_at(int row) const
{
    const int index = home_scroll + row;
    if (index < 0 || index >= static_cast<int>(games.size()))
        return nullptr;
    return &games[index];
}

const CatalogItem *Model::catalog_at(int row) const
{
    const int index = download_scroll + row;
    if (index < 0 || index >= static_cast<int>(filtered.size()))
        return nullptr;
    return &catalog[filtered[index]];
}

const char *Model::region() const
{
    return kRegions[std::clamp(region_index, 0, kRegionCount - 1)];
}

bool Model::is_game_installed(const std::string &title_id) const
{
    return std::any_of(games.begin(), games.end(),
                       [&](const Game &game) { return game.title_id == title_id; });
}

void Model::poll_downloads()
{
    if (!downloads)
        return;

    CatalogUpdate catalog_update;
    if (downloads->poll_catalog(catalog_update)) {
        catalog_loading = false;
        if (catalog_update.ok) {
            catalog_loaded = true;
            catalog_error = catalog_update.error;
            nps_catalog = std::move(catalog_update.entries);
            catalog.clear();
            for (size_t i = 0; i < nps_catalog.size(); ++i) {
                const v2n::NpsEntry &entry = nps_catalog[i];
                CatalogItem item;
                item.title_id = entry.title_id;
                item.region = entry.region;
                item.name = entry.name;
                item.size_bytes = entry.file_size;
                item.size = v2n::format_byte_size(entry.file_size);
                item.source = i;
                item.state = is_game_installed(entry.title_id)
                                 ? CatalogItem::State::Installed
                                 : CatalogItem::State::Available;
                catalog.push_back(std::move(item));
            }
            rebuild_filter();
        } else {
            catalog_loaded = false;
            catalog_error = catalog_update.error.empty() ? "Could not load catalog."
                                                         : catalog_update.error;
        }
        touch();
    }

    InstallUpdate install_update;
    while (downloads->poll_install(install_update)) {
        if (!install_update.finished) {
            if (install_update.fraction >= 0.0f)
                download_progress = install_update.fraction;
            if (!install_update.text.empty())
                download_status = install_update.text;
            if (download_game >= 0 && download_game < static_cast<int>(catalog.size())) {
                CatalogItem &item = catalog[download_game];
                item.state = CatalogItem::State::Installing;
                item.progress = download_progress;
            }
            touch();
            continue;
        }

        if (download_game >= 0 && download_game < static_cast<int>(catalog.size())) {
            CatalogItem &item = catalog[download_game];
            item.state = install_update.ok ? CatalogItem::State::Installed
                                           : CatalogItem::State::Available;
            item.progress = install_update.ok ? 1.0f : 0.0f;
        }
        download_cancelling = false;
        if (install_update.cancelled) {
            download_cancelled = true;
            download_done = false;
            download_failed = false;
            download_progress = 0.0f;
            download_status = "Cancelled";
            download_error.clear();
        } else if (install_update.ok) {
            download_done = true;
            download_failed = false;
            download_cancelled = false;
            download_progress = 1.0f;
            download_status = "Installed";
            if (!games_path_.empty())
                load_games(games_path_);
        } else {
            download_failed = true;
            download_done = false;
            download_cancelled = false;
            download_error = !install_update.error.empty() ? install_update.error
                                                           : install_update.text;
            if (download_error.empty())
                download_error = "Download failed.";
            download_status = download_error;
        }
        touch();
    }
}

bool Model::text_input_active() const
{
    return modal == Modal::None && screen == Screen::Download &&
           download_focus == DownloadFocus::Search;
}

void Model::text_input(const char *utf8)
{
    if (!utf8 || !utf8[0] || !text_input_active())
        return;
    bool changed = false;
    for (const unsigned char *p = reinterpret_cast<const unsigned char *>(utf8); *p; ++p) {
        if (*p < 0x20 || *p == 0x7f)
            continue;
        if (download_query.size() >= 64)
            break;
        download_query.push_back(static_cast<char>(*p));
        changed = true;
    }
    if (changed) {
        download_index = 0;
        download_scroll = 0;
        rebuild_filter();
        touch();
    }
}

void Model::text_backspace()
{
    if (!text_input_active() || download_query.empty())
        return;
    while (!download_query.empty() &&
           (static_cast<unsigned char>(download_query.back()) & 0xC0) == 0x80)
        download_query.pop_back();
    if (!download_query.empty())
        download_query.pop_back();
    download_index = 0;
    download_scroll = 0;
    rebuild_filter();
    touch();
}

void Model::open_search_keyboard(uint32_t now)
{
    if (screen != Screen::Download || download_focus != DownloadFocus::Search ||
        modal != Modal::None)
        return;
    search_keyboard_open = true;
    osk_row = 1;
    osk_col = 0;
    keyboard_at = now;
    touch();
}

void Model::close_search_keyboard()
{
    if (!search_keyboard_open)
        return;
    search_keyboard_open = false;
    touch();
}

void Model::activate_osk_key()
{
    static constexpr const char *kRows[4] = {
        "1234567890",
        "qwertyuiop",
        "asdfghjkl-",
        "zxcvbnm.:_",
    };
    if (osk_row < 4) {
        const int length = static_cast<int>(std::strlen(kRows[osk_row]));
        const char text[2] = { kRows[osk_row][std::clamp(osk_col, 0, length - 1)], '\0' };
        text_input(text);
        return;
    }

    if (osk_col == 0) {
        text_input(" ");
    } else if (osk_col == 1) {
        text_backspace();
    } else if (osk_col == 2) {
        if (!download_query.empty()) {
            download_query.clear();
            download_index = 0;
            download_scroll = 0;
            rebuild_filter();
            touch();
        }
    } else {
        close_search_keyboard();
    }
}

void Model::handle_search_keyboard(Key key, uint32_t)
{
    const int row_length = osk_row == 4 ? 4 : 10;
    if (key == Key::Start) {
        close_search_keyboard();
        download_focus = DownloadFocus::List;
        touch();
        return;
    }
    if (key == Key::Back) {
        close_search_keyboard();
        return;
    }
    if (key == Key::Left) {
        osk_col = (osk_col + row_length - 1) % row_length;
        touch();
    } else if (key == Key::Right) {
        osk_col = (osk_col + 1) % row_length;
        touch();
    } else if (key == Key::Up) {
        if (osk_row == 4) {
            static constexpr int kMapUp[4] = { 1, 4, 6, 8 };
            osk_col = kMapUp[std::clamp(osk_col, 0, 3)];
            osk_row = 3;
        } else if (osk_row > 0) {
            --osk_row;
        }
        touch();
    } else if (key == Key::Down) {
        if (osk_row < 3) {
            ++osk_row;
        } else if (osk_row == 3) {
            if (osk_col <= 3)
                osk_col = 0;
            else if (osk_col <= 5)
                osk_col = 1;
            else if (osk_col <= 7)
                osk_col = 2;
            else
                osk_col = 3;
            osk_row = 4;
        }
        touch();
    } else if (key == Key::Accept) {
        activate_osk_key();
    }
}

void Model::move_home(int step)
{
    const int count = static_cast<int>(games.size());
    if (count == 0)
        return;
    home_index = std::clamp(home_index + step, 0, count - 1);
    if (home_index < home_scroll)
        home_scroll = home_index;
    if (home_index >= home_scroll + home_visible_rows)
        home_scroll = home_index - home_visible_rows + 1;
    touch();
}

void Model::move_download(int step)
{
    const int count = static_cast<int>(filtered.size());
    if (count == 0)
        return;
    download_index = std::clamp(download_index + step, 0, count - 1);
    if (download_index < download_scroll)
        download_scroll = download_index;
    if (download_index >= download_scroll + download_visible_rows)
        download_scroll = download_index - download_visible_rows + 1;
    touch();
}

void Model::select_screen(int step, uint32_t now)
{
    int index = static_cast<int>(screen);
    index = (index + step + 3) % 3;
    screen = static_cast<Screen>(index);
    entered_at = now;
    if (screen == Screen::Download && !catalog_loaded)
        start_catalog_load(false);
    touch();
}

void Model::open_game_menu(uint32_t now)
{
    if (games.empty())
        return;
    menu_game = home_index;
    menu_focus = 0;
    modal = Modal::GameMenu;
    modal_at = now;
    touch();
}

void Model::open_settings()
{
    if (settings_game < 0 || settings_game >= static_cast<int>(games.size()))
        return;
    settings_focus = 0;
    modal = Modal::Settings;
    modal_at = last_update;
    touch();
}

void Model::move_settings(int step)
{
    settings_focus = std::clamp(settings_focus + step, 0, GameSettings::count - 1);
    touch();
}

void Model::set_setting(std::optional<bool> value)
{
    if (settings_game < 0 || settings_game >= static_cast<int>(games.size()))
        return;
    if (settings_focus < 0 || settings_focus >= GameSettings::count)
        return;

    Game &game = games[settings_game];
    const GameSettings previous = game.settings;

    if (settings_focus == 2) {
        const MsaaMode next = msaa_mode_next(game.settings.msaa, value.value_or(true));
        if (next == game.settings.msaa)
            return;
        game.settings.msaa = next;
    } else if (settings_focus == 3) {
        const OverlayMode next = overlay_mode_next(game.settings.overlay, value.value_or(true));
        if (next == game.settings.overlay)
            return;
        game.settings.overlay = next;
    } else {
        bool *field = game.settings.field_at(settings_focus);
        if (!field)
            return;
        const bool next = value.has_value() ? *value : !*field;
        if (next == *field)
            return;
        *field = next;
    }

    if (!game.dir.empty()) {
        GameEntry entry;
        entry.dir = game.dir;
        entry.settings = game.settings;
        std::string error;
        if (!save_game_settings(entry, error)) {
            game.settings = previous;
            show_toast(error.empty() ? "Could not save game settings." : error, last_update);
            return;
        }
    }
    touch();
}

void Model::delete_current_game(uint32_t now)
{
    if (menu_game < 0 || menu_game >= static_cast<int>(games.size()))
        return;
    Game &game = games[menu_game];
    if (game.dir.empty()) {
        show_toast("Demo titles cannot be deleted.", now);
        return;
    }

    const std::string name = game.name;
    std::error_code ec;
    std::filesystem::remove_all(game.dir, ec);
    if (ec) {
        show_toast("Could not delete the game directory: " + ec.message(), now);
        return;
    }
    if (!storage_path_.empty() && !game.title_id.empty()) {
        std::error_code save_ec;
        std::filesystem::remove_all(storage_path_ / "savedata" / game.title_id, save_ec);
    }
    menu_game = 0;
    settings_game = 0;
    modal = Modal::None;
    load_games(games_path_);
    show_toast("Deleted " + name + ".", now);
}

void Model::toggle_web_server(uint32_t now)
{
    if (!web) {
        show_toast("Web UI is unavailable in demo mode.", now);
        return;
    }
    if (web->running()) {
        web->stop();
        web_ui = false;
        web_url.clear();
        show_toast("Web UI stopped.", now);
        return;
    }
    std::string error;
    if (!web->start(error)) {
        web_ui = false;
        web_url.clear();
        show_toast(error.empty() ? "Could not start the Web UI." : error, now);
        return;
    }
    web_ui = true;
    web_url = web->url();
    show_toast("Web UI listening at " + web_url, now);
}

void Model::begin_install()
{
    if (download_index < 0 || download_index >= static_cast<int>(filtered.size()))
        return;
    if (download_game >= 0) {
        show_toast("A download is already in progress.", last_update);
        return;
    }
    CatalogItem &item = catalog[filtered[download_index]];
    if (item.state == CatalogItem::State::Installed) {
        show_toast(item.title_id + " is already installed.", last_update);
        return;
    }

    if (downloads) {
        if (item.source >= nps_catalog.size()) {
            show_toast("The catalog entry is no longer available.", last_update);
            return;
        }
        std::string error;
        if (!downloads->start_install(nps_catalog[item.source], error)) {
            show_toast(error.empty() ? "Could not start the download." : error, last_update);
            return;
        }
    }

    download_game = static_cast<int>(filtered[download_index]);
    download_progress = 0.0f;
    download_done = false;
    download_failed = false;
    download_cancelling = false;
    download_cancelled = false;
    download_error.clear();
    download_status = downloads ? "Starting download..." : "Downloading...";
    item.state = CatalogItem::State::Installing;
    item.progress = 0.0f;
    modal = Modal::Downloading;
    modal_at = last_update;
    touch();
}

void Model::show_toast(std::string text, uint32_t now)
{
    toast = std::move(text);
    toast_at = now;
    touch();
}

void Model::update(uint32_t now)
{
    const uint32_t delta = last_update ? now - last_update : 16;
    last_update = now;

    if (web) {
        web->poll();
        if (web->take_games_changed() && !games_path_.empty())
            load_games(games_path_);
        const bool running = web->running();
        if (web_ui != running) {
            web_ui = running;
            web_url = running ? web->url() : std::string{};
            touch();
        }
    }

    if (splash && now - started_at >= kSplashDuration) {
        splash = false;
        entered_at = now;
        if (screen == Screen::Download && !catalog_loaded)
            start_catalog_load(false);
        touch();
    }

    if (downloads) {
        poll_downloads();
    } else if (download_game >= 0 && download_game < static_cast<int>(catalog.size()) &&
               !download_done && !download_failed && !download_cancelled &&
               !download_cancelling) {
        CatalogItem &item = catalog[download_game];
        item.state = CatalogItem::State::Installing;
        download_progress =
            std::min(1.0f, download_progress + static_cast<float>(delta) / kInstallDuration);
        item.progress = download_progress;
        if (download_progress >= 1.0f) {
            item.state = CatalogItem::State::Installed;
            download_done = true;
        }
        touch();
    }

    if (!toast.empty() && now - toast_at >= kToastDuration) {
        toast.clear();
        touch();
    }
}

bool Model::busy(uint32_t now) const
{
    if (splash ||
        (download_game >= 0 && !download_done && !download_failed && !download_cancelled) ||
        !toast.empty())
        return true;
    if (now - entered_at < kEnterDuration)
        return true;
    if (modal != Modal::None && now - modal_at < kModalDuration)
        return true;
    if (search_keyboard_open && now - keyboard_at < kModalDuration)
        return true;
    return false;
}

void Model::handle(Key key, uint32_t now)
{
    if (splash) {
        if (key == Key::Accept || key == Key::Back || key == Key::Context) {
            splash = false;
            entered_at = now;
            if (screen == Screen::Download && !catalog_loaded)
                start_catalog_load(false);
            touch();
        }
        return;
    }

    if (search_keyboard_open) {
        handle_search_keyboard(key, now);
        return;
    }

    if (modal != Modal::None) {
        if (modal == Modal::Downloading) {
            const bool finished = download_done || download_failed || download_cancelled;
            if (finished && (key == Key::Accept || key == Key::Back ||
                             key == Key::Context)) {
                modal = Modal::None;
                download_game = -1;
                download_progress = 0.0f;
                download_done = false;
                download_failed = false;
                download_cancelling = false;
                download_cancelled = false;
                download_status.clear();
                download_error.clear();
                touch();
            } else if (!finished && key == Key::Back && !download_cancelling) {
                if (downloads && downloads->install_extracting()) {
                    download_cancelling = true;
                    download_status = "Finishing extraction; please wait.";
                    touch();
                } else if (downloads) {
                    downloads->cancel_install();
                    download_cancelling = true;
                    download_status = "Cancelling download...";
                    touch();
                } else {
                    if (download_game >= 0 &&
                        download_game < static_cast<int>(catalog.size())) {
                        CatalogItem &item = catalog[download_game];
                        item.state = CatalogItem::State::Available;
                        item.progress = 0.0f;
                    }
                    download_cancelled = true;
                    download_progress = 0.0f;
                    download_status = "Cancelled";
                    touch();
                }
            }
            return;
        }
        if (key == Key::Back) {
            modal = Modal::None;
            touch();
            return;
        }
        if (modal == Modal::Settings) {
            if (key == Key::Up) {
                move_settings(-1);
            } else if (key == Key::Down) {
                move_settings(1);
            } else if (key == Key::Left) {
                set_setting(false);
            } else if (key == Key::Right) {
                set_setting(true);
            } else if (key == Key::Accept) {
                set_setting(std::nullopt);
            }
            return;
        }
        if (modal == Modal::Quit || modal == Modal::DeleteGame) {
            if (key == Key::Left || key == Key::Right || key == Key::Up || key == Key::Down) {
                confirm_focus = confirm_focus == 0 ? 1 : 0;
                touch();
            } else if (key == Key::Accept) {
                if (confirm_focus == 1) {
                    if (modal == Modal::Quit) {
                        quit_requested = true;
                    } else {
                        delete_current_game(now);
                        return;
                    }
                }
                modal = Modal::None;
                touch();
            }
            return;
        }
        if (modal == Modal::GameMenu) {
            if (key == Key::Up || key == Key::Down) {
                menu_focus = menu_focus == 0 ? 1 : 0;
                touch();
            } else if (key == Key::Accept) {
                if (menu_focus == 0) {
                    settings_game = menu_game;
                    open_settings();
                } else {
                    modal = Modal::DeleteGame;
                    confirm_focus = 0;
                    modal_at = now;
                    touch();
                }
            }
            return;
        }
        if (modal == Modal::About) {
            if (key == Key::Accept || key == Key::Context) {
                modal = Modal::None;
                touch();
            }
            return;
        }
        return;
    }

    if (key == Key::PageUp) {
        select_screen(-1, now);
        return;
    }
    if (key == Key::PageDown) {
        select_screen(1, now);
        return;
    }
    if (key == Key::Start && screen == Screen::Download) {
        download_focus = download_focus == DownloadFocus::Search ? DownloadFocus::List
                                                                  : DownloadFocus::Search;
        touch();
        return;
    }

    switch (screen) {
    case Screen::Home:
        if (key == Key::Up)
            move_home(-1);
        else if (key == Key::Down)
            move_home(1);
        else if (key == Key::Left)
            move_home(-home_visible_rows);
        else if (key == Key::Right)
            move_home(home_visible_rows);
        else if (key == Key::Accept) {
            if (const Game *game = game_at(home_index)) {
#ifdef __APPLE__
                (void)game;
                show_toast("Launching is not supported on macOS.", now);
#else
                if (game->eboot.empty()) {
                    show_toast("This demo title has no eboot.bin.", now);
                } else {
                    launch_request = LaunchRequest{ game->eboot, game->settings };
                    quit_requested = true;
                }
#endif
            }
        } else if (key == Key::Context) {
            open_game_menu(now);
        } else if (key == Key::Back) {
            modal = Modal::Quit;
            confirm_focus = 0;
            modal_at = now;
            touch();
        }
        break;

    case Screen::Download:
        if (key == Key::Left) {
            if (download_focus == DownloadFocus::List)
                move_download(-download_visible_rows);
            return;
        }
        if (key == Key::Right) {
            if (download_focus == DownloadFocus::List)
                move_download(download_visible_rows);
            return;
        }
        if (download_focus == DownloadFocus::List) {
            if (key == Key::Up) {
                if (download_index > 0)
                    move_download(-1);
                else {
                    download_focus = DownloadFocus::Sync;
                    touch();
                }
            } else if (key == Key::Down) {
                move_download(1);
            } else if (key == Key::Accept) {
                begin_install();
            } else if (key == Key::Context) {
                if (downloads)
                    start_catalog_load(true);
                else
                    show_toast("Catalog refreshed.", now);
            } else if (key == Key::Back) {
                screen = Screen::Home;
                entered_at = now;
                touch();
            }
        } else if (download_focus == DownloadFocus::Search) {
            if (key == Key::Down) {
                download_focus = DownloadFocus::Region;
                touch();
            } else if (key == Key::Accept) {
                open_search_keyboard(now);
            } else if (key == Key::Back) {
                screen = Screen::Home;
                entered_at = now;
                touch();
            }
        } else if (download_focus == DownloadFocus::Region) {
            if (key == Key::Up) {
                download_focus = DownloadFocus::Search;
                touch();
            } else if (key == Key::Down) {
                download_focus = DownloadFocus::Sync;
                touch();
            } else if (key == Key::Accept) {
                region_index = (region_index + 1) % kRegionCount;
                download_index = 0;
                download_scroll = 0;
                rebuild_filter();
                touch();
            } else if (key == Key::Back) {
                screen = Screen::Home;
                entered_at = now;
                touch();
            }
        } else if (download_focus == DownloadFocus::Sync) {
            if (key == Key::Up) {
                download_focus = DownloadFocus::Region;
                touch();
            } else if (key == Key::Down) {
                download_focus = DownloadFocus::List;
                touch();
            } else if (key == Key::Accept) {
                if (downloads)
                    start_catalog_load(true);
                else
                    show_toast("Catalog refreshed.", now);
            } else if (key == Key::Back) {
                screen = Screen::Home;
                entered_at = now;
                touch();
            }
        }
        break;

    case Screen::Options:
        if (key == Key::Up) {
            options_index = std::max(0, options_index - 1);
            touch();
        } else if (key == Key::Down) {
            options_index = std::min(1, options_index + 1);
            touch();
        } else if (key == Key::Left) {
            options_index = 0;
            touch();
        } else if (key == Key::Right) {
            options_index = 1;
            touch();
        } else if (key == Key::Accept) {
            if (options_index == 0) {
                toggle_web_server(now);
            } else {
                modal = Modal::About;
                modal_at = now;
                touch();
            }
        } else if (key == Key::Back) {
            screen = Screen::Home;
            entered_at = now;
            touch();
        }
        break;
    }
}
} // namespace launcher::next
