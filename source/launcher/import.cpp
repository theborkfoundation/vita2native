#include "state.h"
#include "extract.h"
#include "http_client.h"
#include "web_server.h"

#include <toml++/toml.hpp>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <fcntl.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <exception>
#include <fstream>
#include <mutex>
#include <sstream>
#include <thread>
#include <utility>
#include <unistd.h>
#ifdef __linux__
#include <sys/syscall.h>
#ifndef RENAME_NOREPLACE
#define RENAME_NOREPLACE (1 << 0)
#endif
#elif defined(__APPLE__)
#include <sys/stdio.h>
#endif

namespace launcher
{
namespace
{
bool is_valid_title_id(const std::string &id)
{
    if (id.empty() || id.size() > 64 || id == "." || id == "..")
        return false;
    for (unsigned char c : id) {
        if (c == '/' || c == '\\' || c < 0x20)
            return false;
    }
    return true;
}

std::string url_encode_component(const std::string &s)
{
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            char buf[4];
            std::snprintf(buf, sizeof(buf), "%%%02X", c);
            out += buf;
        }
    }
    return out;
}

std::vector<std::string> split_lines(const std::string &s)
{
    std::vector<std::string> out;
    size_t pos = 0;
    while (pos < s.size()) {
        size_t nl = s.find('\n', pos);
        std::string line = s.substr(pos, nl == std::string::npos ? s.size() - pos : nl - pos);
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (!line.empty())
            out.push_back(std::move(line));
        if (nl == std::string::npos)
            break;
        pos = nl + 1;
    }
    return out;
}

// Staging and the destination share a directory/filesystem. Never replace an
// existing title, even if it appears after the import begins.
int move_title_no_replace(const fs::path &from, const fs::path &to)
{
#ifdef __linux__
    return static_cast<int>(syscall(SYS_renameat2, AT_FDCWD, from.c_str(), AT_FDCWD,
                                    to.c_str(), RENAME_NOREPLACE));
#elif defined(__APPLE__)
    return renamex_np(from.c_str(), to.c_str(), RENAME_EXCL);
#else
    (void)from;
    (void)to;
    errno = ENOTSUP;
    return -1;
#endif
}

struct ImportEvent {
    enum class Kind { Progress, Finished } kind;
    std::string text;
    int result = 0;
};

// A bounded, single-consumer channel. Sending waits for space; receiving never
// blocks the UI. Closing wakes a sender during shutdown.
template <typename Event> class BoundedQueue {
  public:
    bool send(Event event)
    {
        std::unique_lock<std::mutex> lock(mutex_);
        space_.wait(lock, [&] { return closed_ || queue_.size() < capacity; });
        if (closed_)
            return false;
        queue_.push_back(std::move(event));
        return true;
    }

    bool try_receive(Event &event)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (queue_.empty())
            return false;
        event = std::move(queue_.front());
        queue_.pop_front();
        space_.notify_one();
        return true;
    }

    void close()
    {
        std::lock_guard<std::mutex> lock(mutex_);
        closed_ = true;
        space_.notify_all();
    }

  private:
    static constexpr size_t capacity = 16;
    std::mutex mutex_;
    std::condition_variable space_;
    std::deque<Event> queue_;
    bool closed_ = false;
};

// Shared directory scan + non-replacing move used by both local/Web import and
// Downloader installs. Cleans up stage_dir on success or duplicate.
bool finalize_staged_title(const fs::path &stage_dir, const fs::path &games_path,
                           std::string &title_id_out, std::string &short_status_out,
                           std::string &error_msg_out)
{
    std::error_code ec;
    std::vector<fs::path> outputs;
    fs::directory_iterator it(stage_dir, ec), end;
    while (!ec && it != end) {
        if (it->is_directory(ec) && it->path().filename().string().rfind(".v2n-temp-", 0) != 0)
            outputs.push_back(it->path());
        it.increment(ec);
    }
    if (ec || outputs.size() != 1) {
        short_status_out = "Output invalid";
        error_msg_out = "Import output invalid. See staging folder.";
        return false;
    }

    title_id_out = outputs[0].filename().string();
    const fs::path dest = games_path / title_id_out;
    if (move_title_no_replace(outputs[0], dest) != 0) {
        if (errno == EEXIST || errno == ENOTEMPTY) {
            fs::remove_all(stage_dir, ec);
            short_status_out = "Already exists";
            error_msg_out = "Title already exists: " + title_id_out;
        } else {
            fprintf(stderr, "Could not move title from %s to %s: %s\n", stage_dir.string().c_str(),
                    dest.string().c_str(), std::strerror(errno));
            short_status_out = "Move failed";
            error_msg_out = "Could not move title. Saved in " + stage_dir.string();
        }
        return false;
    }
    fs::remove_all(stage_dir, ec);
    return true;
}

struct CatalogEvent {
    bool ok = false;
    std::vector<NpsEntry> entries;
    std::string error;
};

struct DownloadEvent {
    enum class Kind { Progress, Finished } kind;
    std::string text;
    float progress = -1.0f;
    bool cancelled = false;
    int result = 0;
};
} // namespace

class CatalogWorker {
  public:
    CatalogWorker(fs::path cache_path, bool force_refresh)
        : cache_path_(std::move(cache_path)), force_refresh_(force_refresh),
          thread_([this] { run(); })
    {
    }

    ~CatalogWorker()
    {
        cancel_.store(true);
        queue_.close();
        if (thread_.joinable())
            thread_.join();
    }

    bool try_receive(CatalogEvent &event) { return queue_.try_receive(event); }

  private:
    void run()
    {
        CatalogEvent ev;
        if (!force_refresh_ && load_nps_cache(cache_path_, ev.entries)) {
            ev.ok = true;
            queue_.send(std::move(ev));
            return;
        }

        std::string body;
        std::string err;
        if (!http_get_to_memory(nps_games_tsv_url, body, err, &cancel_)) {
            if (load_nps_cache(cache_path_, ev.entries)) {
                ev.ok = true;
                ev.error = "Using cached catalog (" + err + ")";
            } else {
                ev.ok = false;
                ev.error = err.empty() ? "Could not download PSV_GAMES.tsv." : err;
            }
            queue_.send(std::move(ev));
            return;
        }

        ev.entries = parse_nps_tsv(body);
        if (ev.entries.empty()) {
            if (load_nps_cache(cache_path_, ev.entries)) {
                ev.ok = true;
                ev.error = "Downloaded catalog empty; using cache.";
            } else {
                ev.ok = false;
                ev.error = "No valid PSV games found in PSV_GAMES.tsv.";
            }
            queue_.send(std::move(ev));
            return;
        }

        std::string cache_err;
        save_nps_cache(cache_path_, body, cache_err);
        ev.ok = true;
        queue_.send(std::move(ev));
    }

    fs::path cache_path_;
    bool force_refresh_ = false;
    std::atomic<bool> cancel_{ false };
    BoundedQueue<CatalogEvent> queue_;
    std::thread thread_;
};

class DownloadWorker {
  public:
    DownloadWorker(NpsEntry entry, fs::path dl_dir, fs::path stage_dir)
        : entry_(std::move(entry)), dl_dir_(std::move(dl_dir)), stage_dir_(std::move(stage_dir)),
          thread_([this] { run(); })
    {
    }

    ~DownloadWorker()
    {
        cancel_.store(true);
        queue_.close();
        if (thread_.joinable())
            thread_.join();
    }

    void request_cancel() { cancel_.store(true); }
    bool in_extraction() const { return extracting_.load(); }
    bool try_receive(DownloadEvent &event) { return queue_.try_receive(event); }

  private:
    void run()
    {
        const fs::path pkg_path = dl_dir_ / (entry_.title_id + ".pkg");
        auto send_prog = [&](std::string text, float pct) {
            queue_.send({ DownloadEvent::Kind::Progress, std::move(text), pct, false, 0 });
        };

        auto last_emit = std::chrono::steady_clock::now() - std::chrono::seconds(1);
        int last_pct = -1;
        std::string err;
        send_prog("Connecting...", 0.0f);

        const bool fetched = http_get_to_file(
            entry_.pkg_url, pkg_path, err, &cancel_, [&](uint64_t done, uint64_t total) {
                const uint64_t eff_total = total > 0 ? total : entry_.file_size;
                const int pct = eff_total > 0
                                    ? static_cast<int>(std::min<uint64_t>(100, (done * 100) / eff_total))
                                    : -1;
                const auto now = std::chrono::steady_clock::now();
                const bool due = (now - last_emit >= std::chrono::milliseconds(150)) ||
                                 (pct >= 0 && pct != last_pct) ||
                                 (eff_total > 0 && done >= eff_total);
                if (!due)
                    return;
                last_emit = now;
                last_pct = pct;

                std::string text = "Downloading " + format_byte_size(done);
                float bar = -1.0f;
                if (eff_total > 0) {
                    text += " / " + format_byte_size(eff_total) + " (" + std::to_string(pct) + "%)";
                    bar = 0.80f * static_cast<float>(done) / static_cast<float>(eff_total);
                }
                send_prog(std::move(text), bar);
            });

        if (!fetched) {
            std::error_code ec;
            fs::remove_all(dl_dir_, ec);
            fs::remove_all(stage_dir_, ec);
            queue_.send({ DownloadEvent::Kind::Finished, err, 0.0f, cancel_.load(), 1 });
            return;
        }

        if (cancel_.load()) {
            std::error_code ec;
            fs::remove_all(dl_dir_, ec);
            fs::remove_all(stage_dir_, ec);
            queue_.send({ DownloadEvent::Kind::Finished, "Download cancelled.", 0.0f, true, 1 });
            return;
        }

        if (!entry_.sha256.empty()) {
            send_prog("Verifying package SHA-256...", 0.82f);
            if (!verify_file_sha256(pkg_path, entry_.sha256, err)) {
                std::error_code ec;
                fs::remove_all(dl_dir_, ec);
                fs::remove_all(stage_dir_, ec);
                queue_.send({ DownloadEvent::Kind::Finished, err, 0.0f, false, 1 });
                return;
            }
        }

        if (cancel_.load()) {
            std::error_code ec;
            fs::remove_all(dl_dir_, ec);
            fs::remove_all(stage_dir_, ec);
            queue_.send({ DownloadEvent::Kind::Finished, "Download cancelled.", 0.0f, true, 1 });
            return;
        }

        extracting_.store(true);
        int result = -1;
        const std::string log_path = (stage_dir_ / "import.log").string();
        std::FILE *log = std::fopen(log_path.c_str(), "w");
        if (log) {
            result = 1;
            try {
                V2nExtractOptions options;
                const std::string pkg_str = pkg_path.string();
                const std::string stage_str = stage_dir_.string();
                options.pkg_path = pkg_str.c_str();
                options.zrif = entry_.zrif.c_str();
                options.out_dir = stage_str.c_str();
                options.log = log;
                options.progress_context = this;
                options.progress = [](void *context, const char *message) {
                    auto *self = static_cast<DownloadWorker *>(context);
                    float pct = 0.85f;
                    if (std::strstr(message, "game files"))
                        pct = 0.90f;
                    else if (std::strstr(message, "executables"))
                        pct = 0.96f;
                    self->queue_.send({ DownloadEvent::Kind::Progress, message, pct, false, 0 });
                };
                result = v2n_extract_package(options);
            } catch (const std::exception &e) {
                std::fprintf(log, "Download install failed: %s\n", e.what());
            } catch (...) {
                std::fprintf(log, "Download install failed: unexpected exception\n");
            }
            std::fclose(log);
        }

        std::error_code ec;
        fs::remove_all(dl_dir_, ec);
        if (result != 0) {
            const std::string msg =
                result < 0 ? "Could not create import log."
                           : "Install failed. Log: " + (stage_dir_ / "import.log").string();
            queue_.send({ DownloadEvent::Kind::Finished, msg, 0.0f, false, result });
            return;
        }
        queue_.send({ DownloadEvent::Kind::Finished, "Installed", 1.0f, false, 0 });
    }

    NpsEntry entry_;
    fs::path dl_dir_;
    fs::path stage_dir_;
    std::atomic<bool> cancel_{ false };
    std::atomic<bool> extracting_{ false };
    BoundedQueue<DownloadEvent> queue_;
    std::thread thread_;
};

class ImportWorker {
  public:
    ImportWorker(std::string package, std::string license, std::string output)
        : thread_([this, package = std::move(package), license = std::move(license),
                   output = std::move(output)] {
              int result = -1;
              const std::string log_path = output + "/import.log";
              std::FILE *log = std::fopen(log_path.c_str(), "w");
              if (log) {
                  result = 1;
                  try {
                      V2nExtractOptions options;
                      options.pkg_path = package.c_str();
                      options.work_bin = license.c_str();
                      options.out_dir = output.c_str();
                      options.log = log;
                      options.progress_context = &channel_;
                      options.progress = [](void *context, const char *message) {
                          static_cast<BoundedQueue<ImportEvent> *>(context)->send(
                              {ImportEvent::Kind::Progress, message});
                      };
                      result = v2n_extract_package(options);
                  } catch (const std::exception &e) {
                      std::fprintf(log, "Import failed: %s\n", e.what());
                  } catch (...) {
                      std::fprintf(log, "Import failed: unexpected exception\n");
                  }
                  std::fclose(log);
              }
              channel_.send({ImportEvent::Kind::Finished, {}, result});
          })
    {
    }

    ~ImportWorker()
    {
        channel_.close();
        if (thread_.joinable())
            thread_.join();
    }

    bool try_receive(ImportEvent &event) { return channel_.try_receive(event); }

  private:
    BoundedQueue<ImportEvent> channel_;
    std::thread thread_;
};

State::State(Config settings, std::string error)
    : config(std::move(settings)), config_error(std::move(error))
{
    if (config_error.empty())
        refresh_games();
    if (games.empty()) {
        home_focus = HomeFocus::WebUI;
        previous_home_focus = HomeFocus::WebUI;
    }
}
State::~State()
{
    stop_web_server();
    dl_worker.reset();
    catalog_worker.reset();
    worker.reset();
}

void State::start_catalog_load(bool force_refresh)
{
    if (catalog_loading)
        return;
    catalog_worker.reset();
    catalog_loading = true;
    catalog_error.clear();
    const fs::path cache_dir =
        config.storage_path.empty() ? (config.games_path / ".cache") : (config.storage_path / "cache");
    const fs::path cache_path = cache_dir / "PSV_GAMES.tsv";
    try {
        catalog_worker = std::make_unique<CatalogWorker>(cache_path, force_refresh);
    } catch (const std::exception &err) {
        catalog_loading = false;
        catalog_error = std::string("Could not start catalog fetch: ") + err.what();
        show_toast(catalog_error, ToastKind::Error);
    }
}

void State::start_download_install(const NpsEntry &entry)
{
    if (import_running()) {
        show_toast("Another import is running; please wait.", ToastKind::Warning);
        return;
    }
    if (is_game_installed(entry.title_id)) {
        dl_modal = DownloadModal::None;
        show_toast(entry.title_id + " is already installed.", ToastKind::Info);
        return;
    }

    std::error_code ec;
    fs::create_directories(config.games_path, ec);
    if (ec) {
        dl_modal = DownloadModal::None;
        show_toast("Could not create games directory.", ToastKind::Error);
        return;
    }

    auto make_temp_dir = [&](const char *prefix) -> fs::path {
        std::string tmpl = (config.games_path / prefix).string();
        std::vector<char> buf(tmpl.begin(), tmpl.end());
        buf.push_back(0);
        char *p = mkdtemp(buf.data());
        return p ? fs::path(p) : fs::path{};
    };

    const fs::path dl_dir = make_temp_dir(".v2n-dl-XXXXXX");
    const fs::path stage_dir = make_temp_dir(".v2n-import-XXXXXX");
    if (dl_dir.empty() || stage_dir.empty()) {
        if (!dl_dir.empty())
            fs::remove_all(dl_dir, ec);
        if (!stage_dir.empty())
            fs::remove_all(stage_dir, ec);
        dl_modal = DownloadModal::None;
        show_toast("Could not create staging directories.", ToastKind::Error);
        return;
    }

    stage = stage_dir;
    dl_target = entry;
    dl_modal = DownloadModal::Progress;
    dl_cancelling = false;
    dl_progress = 0.0f;
    dl_status_text = "Starting download...";
    ++dl_progress_revision;

    try {
        dl_worker = std::make_unique<DownloadWorker>(entry, dl_dir, stage_dir);
    } catch (const std::exception &) {
        fs::remove_all(dl_dir, ec);
        fs::remove_all(stage_dir, ec);
        stage.clear();
        dl_modal = DownloadModal::None;
        show_toast("Could not start download worker.", ToastKind::Error);
    }
}

void State::request_download_cancel()
{
    if (!dl_worker)
        return;
    if (dl_worker->in_extraction()) {
        show_toast("Finishing extraction; please wait.", ToastKind::Warning);
        return;
    }
    if (!dl_cancelling) {
        dl_cancelling = true;
        dl_status_text = "Cancelling download...";
        ++dl_progress_revision;
        dl_worker->request_cancel();
    }
}

bool State::web_server_running() const
{
    return web_server && web_server->running();
}

std::string State::web_server_url() const
{
    return web_server ? web_server->url() : std::string{};
}

void State::stop_web_server()
{
    if (web_server) {
        web_server->stop();
        web_server.reset();
    }
}

void State::toggle_web_server()
{
    if (web_server_running()) {
        stop_web_server();
        show_toast("Web UI stopped.", ToastKind::Info);
        return;
    }
    auto server = std::make_unique<WebServer>();
    WebServer::Callbacks cb;
    cb.status_json = [this] { return web_status_json(); };
    cb.games_json = [this] { return web_games_json(); };
    cb.game_asset = [this](const std::string &title_id, const std::string &kind,
                           const std::string &name, fs::path &out_path) -> bool {
        if (!is_valid_title_id(title_id))
            return false;
        const auto list = scan_games(config.games_path);
        for (const auto &g : list) {
            if (g.title_id != title_id)
                continue;
            if (kind == "art" && !g.art.empty()) {
                out_path = g.art;
                return true;
            }
            if (kind == "icon" && !g.icon.empty()) {
                out_path = g.icon;
                return true;
            }
            if (kind == "screenshot" && !name.empty()) {
                for (const auto &shot : g.screenshots) {
                    if (shot.filename().string() == name) {
                        out_path = shot;
                        return true;
                    }
                }
            }
            return false;
        }
        return false;
    };
    cb.update_game_meta = [this](const std::string &title_id, const MultipartForm &form,
                                 std::string &error_out) -> bool {
        if (!is_valid_title_id(title_id)) {
            error_out = "Invalid title ID.";
            return false;
        }
        std::error_code ec;
        const fs::path game_dir = config.games_path / title_id;
        if (!fs::is_directory(game_dir, ec)) {
            error_out = "Game not found.";
            return false;
        }
        const fs::path toml_path = game_dir / "v2n.toml";
        toml::table root;
        if (fs::is_regular_file(toml_path, ec)) {
            try {
                root = toml::parse_file(toml_path.string());
            } catch (...) {
                root = toml::table{};
            }
        }
        if (!root.contains("meta") || !root["meta"].is_table())
            root.insert_or_assign("meta", toml::table{});
        if (!root.contains("media") || !root["media"].is_table())
            root.insert_or_assign("media", toml::table{});
        auto &meta = *root["meta"].as_table();
        auto &media = *root["media"].as_table();

        auto set_str = [&](const char *key) {
            const auto it = form.fields.find(key);
            if (it == form.fields.end())
                return;
            if (it->second.empty())
                meta.erase(key);
            else
                meta.insert_or_assign(key, it->second);
        };
        set_str("name");
        set_str("description");
        set_str("category");
        set_str("rating");

        const fs::path media_dir = game_dir / "v2n-media";
        auto save_single_asset = [&](const char *field, const char *remove_field,
                                     const char *toml_key, const char *base_name) {
            if (auto rm = form.fields.find(remove_field);
                rm != form.fields.end() && rm->second == "1") {
                media.erase(toml_key);
                return;
            }
            const auto fit = form.files.find(field);
            if (fit == form.files.end() || fit->second.empty())
                return;
            fs::create_directories(media_dir, ec);
            const auto &up = fit->second.front();
            const std::string ext = up.path.extension().string();
            const fs::path dest = media_dir / (std::string(base_name) + ext);
            fs::copy_file(up.path, dest, fs::copy_options::overwrite_existing, ec);
            if (!ec)
                media.insert_or_assign(toml_key, std::string("v2n-media/") + dest.filename().string());
        };
        save_single_asset("art", "removeArt", "art", "art");
        save_single_asset("icon", "removeIcon", "icon", "icon");
        media.erase("boxart");

        std::vector<std::string> shots;
        if (const auto *arr = media["screenshots"].as_array()) {
            for (const auto &el : *arr) {
                if (auto s = el.value<std::string>())
                    shots.push_back(*s);
            }
        } else if (auto s = media["screenshots"].value<std::string>()) {
            shots.push_back(*s);
        }

        if (auto rm_it = form.fields.find("removeScreenshots"); rm_it != form.fields.end()) {
            const auto to_remove = split_lines(rm_it->second);
            shots.erase(std::remove_if(shots.begin(), shots.end(),
                                       [&](const std::string &s) {
                                           const std::string fname = fs::path(s).filename().string();
                                           return std::find(to_remove.begin(), to_remove.end(),
                                                            fname) != to_remove.end();
                                       }),
                        shots.end());
        }

        if (auto sit = form.files.find("screenshots"); sit != form.files.end()) {
            fs::create_directories(media_dir, ec);
            size_t idx = 1;
            for (const auto &up : sit->second) {
                const std::string ext = up.path.extension().string();
                fs::path dest;
                do {
                    dest = media_dir / ("screenshot-" + std::to_string(idx++) + ext);
                } while (fs::exists(dest, ec));
                fs::copy_file(up.path, dest, fs::copy_options::overwrite_existing, ec);
                if (!ec)
                    shots.push_back(std::string("v2n-media/") + dest.filename().string());
            }
        }

        if (shots.empty()) {
            media.erase("screenshots");
        } else {
            toml::array arr;
            for (const auto &s : shots)
                arr.push_back(s);
            media.insert_or_assign("screenshots", std::move(arr));
        }

        std::ostringstream oss;
        oss << root << "\n";
        std::ofstream out(toml_path, std::ios::binary | std::ios::trunc);
        if (!out) {
            error_out = "Could not write v2n.toml.";
            return false;
        }
        const std::string text = oss.str();
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        out.close();

        std::lock_guard<std::mutex> lock(web_mutex);
        pending_games_refresh = true;
        return true;
    };
    cb.delete_game = [this](const std::string &title_id, std::string &error_out) -> bool {
        if (!is_valid_title_id(title_id)) {
            error_out = "Invalid title ID.";
            return false;
        }
        std::error_code ec;
        const fs::path game_dir = config.games_path / title_id;
        if (!fs::is_directory(game_dir, ec)) {
            error_out = "Game not found.";
            return false;
        }
        fs::remove_all(game_dir, ec);
        if (ec) {
            error_out = "Could not delete game directory.";
            return false;
        }
        std::lock_guard<std::mutex> lock(web_mutex);
        pending_games_refresh = true;
        return true;
    };
    cb.is_busy = [this] {
        std::lock_guard<std::mutex> lock(web_mutex);
        return active_import_id != 0 || pending_web_import.has_value() || dl_worker != nullptr;
    };
    cb.submit_import = [this](const fs::path &p, const fs::path &lic, const fs::path &upload_dir,
                              std::string display_name) -> bool {
        std::lock_guard<std::mutex> lock(web_mutex);
        if (active_import_id != 0 || pending_web_import.has_value())
            return false;
        pending_web_import = PendingWebImport{ p, lic, upload_dir, std::move(display_name) };
        return true;
    };
    if (!server->start(config.games_path, std::move(cb), 8080)) {
        show_toast(server->last_error().empty() ? "Could not start web server."
                                                : server->last_error(),
                   ToastKind::Error);
        return;
    }
    web_server = std::move(server);
    show_toast("Web UI listening at " + web_server->url(), ToastKind::Success);
}

std::string State::web_games_json() const
{
    const auto list = scan_games(config.games_path);
    std::string out = "[";
    for (size_t i = 0; i < list.size(); ++i) {
        if (i > 0)
            out += ',';
        const auto &g = list[i];
        const std::string enc_id = url_encode_component(g.title_id);
        out += "{\"titleId\":\"" + json_escape(g.title_id) + "\",\"name\":\"" +
               json_escape(g.name) + "\",\"description\":\"" + json_escape(g.description) +
               "\",\"category\":\"" + json_escape(g.category) + "\",\"rating\":\"" +
               json_escape(g.rating) + "\",\"hasArt\":" + (g.art.empty() ? "false" : "true") +
               ",\"hasIcon\":" + (g.icon.empty() ? "false" : "true") +
               ",\"artUrl\":" +
               (g.art.empty() ? "null"
                              : ("\"/api/games/" + enc_id + "/asset?kind=art\"")) +
               ",\"iconUrl\":" +
               (g.icon.empty() ? "null"
                               : ("\"/api/games/" + enc_id + "/asset?kind=icon\"")) +
               ",\"screenshots\":[";
        for (size_t s = 0; s < g.screenshots.size(); ++s) {
            if (s > 0)
                out += ',';
            const std::string fname = g.screenshots[s].filename().string();
            out += "{\"name\":\"" + json_escape(fname) + "\",\"url\":\"/api/games/" + enc_id +
                   "/asset?kind=screenshot&name=" + url_encode_component(fname) + "\"}";
        }
        out += "]}";
    }
    out += "]";
    return out;
}

std::string State::web_status_json() const
{
    std::lock_guard<std::mutex> lock(web_mutex);
    const bool busy = active_import_id != 0 || pending_web_import.has_value();
    std::string out = "{\"busy\":";
    out += busy ? "true" : "false";
    out += ",\"history\":[";
    for (size_t i = 0; i < import_history.size(); ++i) {
        if (i > 0)
            out += ',';
        const auto &e = import_history[i];
        const char *channel = e.channel == ImportChannel::Downloader ? "Downloader" : "Web";
        const char *status = e.status == ImportStatus::Running
                                 ? "running"
                                 : (e.status == ImportStatus::Success ? "success" : "failed");
        out += "{\"id\":" + std::to_string(e.id) + ",\"channel\":\"" + channel +
               "\",\"title\":\"" + json_escape(e.title) + "\",\"status\":\"" + status +
               "\",\"statusText\":\"" + json_escape(e.status_text) + "\"}";
    }
    out += "]}";
    return out;
}

void State::begin_import(const fs::path &pkg_path, const fs::path &lic_path, ImportChannel channel,
                         std::string display_name, fs::path cleanup_dir)
{
    auto cleanup_upload = [&] {
        if (!cleanup_dir.empty()) {
            std::error_code rm_ec;
            fs::remove_all(cleanup_dir, rm_ec);
        }
    };
    auto record_failure = [&](const std::string &err_text) {
        std::lock_guard<std::mutex> lock(web_mutex);
        import_history.insert(import_history.begin(),
                              ImportHistoryEntry{ next_import_id++, channel,
                                                  std::move(display_name), err_text,
                                                  ImportStatus::Failed });
        ++import_history_revision;
        message = err_text;
        show_toast(err_text, ToastKind::Error);
    };

    std::error_code ec;
    fs::create_directories(config.games_path, ec);
    if (ec) {
        cleanup_upload();
        record_failure("Could not create games directory.");
        return;
    }
    std::string temp = (config.games_path / ".v2n-import-XXXXXX").string();
    std::vector<char> buf(temp.begin(), temp.end());
    buf.push_back(0);
    char *p = mkdtemp(buf.data());
    if (!p) {
        cleanup_upload();
        record_failure("Could not create import directory.");
        return;
    }
    stage = p;
    upload_cleanup_dir = std::move(cleanup_dir);
    message = "Importing... Please wait.";

    uint64_t id = 0;
    {
        std::lock_guard<std::mutex> lock(web_mutex);
        id = next_import_id++;
        active_import_id = id;
        import_history.insert(import_history.begin(),
                              ImportHistoryEntry{ id, channel, std::move(display_name),
                                                  "Starting...", ImportStatus::Running });
        ++import_history_revision;
    }

    try {
        worker = std::make_unique<ImportWorker>(pkg_path.string(), lic_path.string(), stage.string());
    } catch (const std::exception &) {
        std::error_code rm_ec;
        fs::remove_all(stage, rm_ec);
        if (!upload_cleanup_dir.empty()) {
            fs::remove_all(upload_cleanup_dir, rm_ec);
            upload_cleanup_dir.clear();
        }
        std::lock_guard<std::mutex> lock(web_mutex);
        active_import_id = 0;
        for (auto &entry : import_history) {
            if (entry.id == id) {
                entry.status = ImportStatus::Failed;
                entry.status_text = "Could not start worker.";
                break;
            }
        }
        ++import_history_revision;
        message = "Could not start import worker.";
        show_toast("Could not start import worker.", ToastKind::Error);
    }
}

void State::poll()
{
    update_toast();
    bool need_refresh = false;
    {
        std::lock_guard<std::mutex> lock(web_mutex);
        if (pending_games_refresh) {
            need_refresh = true;
            pending_games_refresh = false;
        }
    }
    if (need_refresh)
        refresh_games();
    if (catalog_worker) {
        CatalogEvent cev;
        if (catalog_worker->try_receive(cev)) {
            catalog_worker.reset();
            catalog_loading = false;
            catalog_loaded = cev.ok;
            if (cev.ok) {
                catalog = std::move(cev.entries);
                ++catalog_revision;
                rebuild_catalog_filter();
                if (!cev.error.empty()) {
                    catalog_error = cev.error;
                    show_toast(cev.error, ToastKind::Warning);
                } else {
                    catalog_error.clear();
                }
            } else {
                catalog_error = cev.error;
                show_toast(cev.error, ToastKind::Error);
            }
        }
    }

    if (dl_worker) {
        DownloadEvent dev;
        while (dl_worker && dl_worker->try_receive(dev)) {
            if (dev.kind == DownloadEvent::Kind::Progress) {
                dl_status_text = std::move(dev.text);
                dl_progress = dev.progress;
                ++dl_progress_revision;
                continue;
            }
            dl_worker.reset();
            dl_modal = DownloadModal::None;
            dl_cancelling = false;
            ++dl_progress_revision;
            const std::string fallback_title =
                dl_target.has_value() ? (dl_target->name + " (" + dl_target->title_id + ")")
                                      : "Title";
            if (dev.result != 0) {
                if (dev.cancelled) {
                    std::error_code ec;
                    fs::remove_all(stage, ec);
                    stage.clear();
                    show_toast("Download cancelled.", ToastKind::Info);
                } else {
                    show_toast(dev.text.empty() ? "Download failed." : dev.text, ToastKind::Error);
                }
                dl_target.reset();
                return;
            }

            std::string title_id, short_err, err_msg;
            if (!finalize_staged_title(stage, config.games_path, title_id, short_err, err_msg)) {
                show_toast(err_msg, ToastKind::Error);
                dl_target.reset();
                return;
            }
            stage.clear();
            refresh_games();
            std::string display_title = fallback_title;
            for (const auto &g : games) {
                if (g.title_id == title_id && !g.name.empty()) {
                    display_title = g.name + " (" + title_id + ")";
                    break;
                }
            }
            dl_target.reset();
            show_toast("Installed " + display_title, ToastKind::Success);
            return;
        }
        return;
    }

    if (!worker) {
        std::optional<PendingWebImport> pending;
        {
            std::lock_guard<std::mutex> lock(web_mutex);
            if (pending_web_import.has_value()) {
                pending = std::move(pending_web_import);
                pending_web_import.reset();
            }
        }
        if (pending.has_value()) {
            begin_import(pending->pkg, pending->license, ImportChannel::Web,
                         std::move(pending->display_name), std::move(pending->upload_dir));
        }
        return;
    }

    auto update_active_entry = [&](const std::string &status_text,
                                   std::optional<ImportStatus> final_status = std::nullopt,
                                   std::optional<std::string> final_title = std::nullopt) {
        std::lock_guard<std::mutex> lock(web_mutex);
        for (auto &entry : import_history) {
            if (entry.id == active_import_id) {
                if (final_title.has_value())
                    entry.title = *final_title;
                entry.status_text = status_text;
                if (final_status.has_value())
                    entry.status = *final_status;
                break;
            }
        }
        if (final_status.has_value())
            active_import_id = 0;
        ++import_history_revision;
    };

    ImportEvent event;
    while (worker->try_receive(event)) {
        if (event.kind == ImportEvent::Kind::Progress) {
            message = event.text;
            update_active_entry(event.text);
            continue;
        }
        worker.reset(); // Joins the finished thread before its channel is destroyed.
        if (!upload_cleanup_dir.empty()) {
            std::error_code rm_ec;
            fs::remove_all(upload_cleanup_dir, rm_ec);
            upload_cleanup_dir.clear();
        }
        if (event.result != 0) {
            message = event.result < 0 ? "Could not create import log."
                                       : "Import failed. Log: " + (stage / "import.log").string();
            update_active_entry(event.result < 0 ? "Log error" : "Failed", ImportStatus::Failed);
            show_toast(message, ToastKind::Error);
            return;
        }
        std::string title_id, short_status, err_msg;
        if (!finalize_staged_title(stage, config.games_path, title_id, short_status, err_msg)) {
            message = err_msg;
            update_active_entry(short_status, ImportStatus::Failed, title_id);
            show_toast(message, ToastKind::Error);
            return;
        }
        stage.clear();
        refresh_games();
        std::string display_title = title_id;
        for (const auto &g : games) {
            if (g.title_id == title_id && !g.name.empty()) {
                display_title = g.name + " (" + title_id + ")";
                break;
            }
        }
        message = "Import complete: " + title_id;
        update_active_entry("Imported", ImportStatus::Success, display_title);
        show_toast("Imported " + display_title, ToastKind::Success);
        return;
    }
}
} // namespace launcher
