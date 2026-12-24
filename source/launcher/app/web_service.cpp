#include "web_service.h"

#include "../library.h"
#include "../web_server.h"
#include "extract.h"
#include "staging.h"

#include <httplib.h>
#include <nlohmann/json.hpp>
#include <toml++/toml.hpp>

#include <atomic>
#include <algorithm>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <fstream>
#include <mutex>
#include <optional>
#include <sstream>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include <unistd.h>

namespace launcher::next
{
namespace fs = std::filesystem;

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

std::vector<std::string> split_lines(const std::string &text)
{
    std::vector<std::string> out;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t nl = text.find('\n', pos);
        std::string line = text.substr(pos, nl == std::string::npos ? text.size() - pos : nl - pos);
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

bool write_toml_atomic(const fs::path &toml_path, const toml::table &root,
                       std::string &error_out)
{
    std::ostringstream stream;
    stream << root << "\n";
    const std::string text = stream.str();

    static std::atomic<uint64_t> sequence{ 0 };
    const fs::path tmp_path =
        toml_path.parent_path() /
        ("v2n.toml.tmp." + std::to_string(static_cast<long>(getpid())) + "." +
         std::to_string(sequence.fetch_add(1)));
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
            std::error_code ignore;
            fs::remove(tmp_path, ignore);
            return false;
        }
    }
    std::error_code ec;
    fs::rename(tmp_path, toml_path, ec);
    if (ec) {
        error_out = "Could not save v2n.toml: " + ec.message();
        std::error_code ignore;
        fs::remove(tmp_path, ignore);
        return false;
    }
    return true;
}

template <typename Event> class BoundedQueue
{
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

struct ImportEvent {
    enum class Kind { Progress, Finished } kind;
    std::string text;
    int result = 0;
};

class ImportWorker
{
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
                              { ImportEvent::Kind::Progress, message });
                      };
                      result = v2n_extract_package(options);
                  } catch (const std::exception &error) {
                      std::fprintf(log, "Import failed: %s\n", error.what());
                  } catch (...) {
                      std::fprintf(log, "Import failed: unexpected exception\n");
                  }
                  std::fclose(log);
              }
              channel_.send({ ImportEvent::Kind::Finished, {}, result });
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

struct PendingImport {
    fs::path package;
    fs::path license;
    fs::path upload_dir;
    std::string display_name;
};

enum class ImportStatus { Running, Success, Failed };

struct HistoryEntry {
    uint64_t id = 0;
    std::string title;
    std::string status_text;
    ImportStatus status = ImportStatus::Running;
};
} // namespace

struct WebService::Impl {
    fs::path games_path;
    fs::path storage_path;
    WebServer server;
    std::unique_ptr<ImportWorker> worker;
    std::optional<PendingImport> pending;
    fs::path stage;
    fs::path upload_cleanup_dir;
    std::atomic<bool> import_running{ false };
    mutable std::mutex mutex;
    std::vector<HistoryEntry> history;
    uint64_t next_id = 1;
    uint64_t active_id = 0;
    bool games_changed = false;

    Impl(fs::path games, fs::path storage)
        : games_path(std::move(games)), storage_path(std::move(storage))
    {
    }

    ~Impl()
    {
        server.stop();
        worker.reset();
    }

    std::string status_json() const
    {
        std::lock_guard<std::mutex> lock(mutex);
        const bool busy = import_running.load() || pending.has_value();
        nlohmann::json list = nlohmann::json::array();
        for (const HistoryEntry &entry : history) {
            const char *status = entry.status == ImportStatus::Running
                                     ? "running"
                                     : (entry.status == ImportStatus::Success ? "success" : "failed");
            list.push_back({
                { "id", entry.id },
                { "channel", "Web" },
                { "title", entry.title },
                { "status", status },
                { "statusText", entry.status_text },
            });
        }
        return nlohmann::json({ { "busy", busy }, { "history", std::move(list) } }).dump();
    }

    std::string games_json() const
    {
        const auto games = scan_games(games_path);
        nlohmann::json array = nlohmann::json::array();
        for (const GameEntry &game : games) {
            const std::string id = httplib::encode_uri_component(game.title_id);
            nlohmann::json shots = nlohmann::json::array();
            for (const auto &shot : game.screenshots) {
                const std::string name = shot.filename().string();
                shots.push_back({
                    { "name", name },
                    { "url", "/api/games/" + id + "/asset?kind=screenshot&name=" +
                                 httplib::encode_query_component(name, false) },
                });
            }
            array.push_back({
                { "titleId", game.title_id },
                { "name", game.name },
                { "description", game.description },
                { "category", game.category },
                { "rating", game.rating },
                { "hasArt", !game.art.empty() },
                { "hasIcon", !game.icon.empty() },
                { "artUrl", game.art.empty()
                                ? nlohmann::json(nullptr)
                                : nlohmann::json("/api/games/" + id + "/asset?kind=art") },
                { "iconUrl", game.icon.empty()
                                 ? nlohmann::json(nullptr)
                                 : nlohmann::json("/api/games/" + id + "/asset?kind=icon") },
                { "screenshots", std::move(shots) },
            });
        }
        return array.dump();
    }

    bool game_asset(const std::string &title_id, const std::string &kind, const std::string &name,
                    fs::path &out_path) const
    {
        if (!is_valid_title_id(title_id))
            return false;
        const auto games = scan_games(games_path);
        for (const GameEntry &game : games) {
            if (game.title_id != title_id)
                continue;
            if (kind == "art" && !game.art.empty()) {
                out_path = game.art;
                return true;
            }
            if (kind == "icon" && !game.icon.empty()) {
                out_path = game.icon;
                return true;
            }
            if (kind == "screenshot" && !name.empty()) {
                for (const auto &shot : game.screenshots) {
                    if (shot.filename().string() == name) {
                        out_path = shot;
                        return true;
                    }
                }
            }
            return false;
        }
        return false;
    }

    bool update_game_meta(const std::string &title_id, const MultipartForm &form,
                          std::string &error_out)
    {
        if (!is_valid_title_id(title_id)) {
            error_out = "Invalid title ID.";
            return false;
        }
        std::error_code ec;
        const fs::path game_dir = games_path / title_id;
        if (!fs::is_directory(game_dir, ec)) {
            error_out = "Game not found.";
            return false;
        }
        const fs::path toml_path = game_dir / "v2n.toml";
        if (fs::exists(toml_path, ec) && !fs::is_regular_file(toml_path, ec)) {
            error_out = "v2n.toml is not a regular file.";
            return false;
        }
        toml::table root;
        if (fs::is_regular_file(toml_path, ec)) {
            try {
                root = toml::parse_file(toml_path.string());
            } catch (const std::exception &error) {
                error_out = std::string("Could not parse v2n.toml: ") + error.what();
                return false;
            }
        }
        if (!root.contains("meta") || !root["meta"].is_table())
            root.insert_or_assign("meta", toml::table{});
        if (!root.contains("media") || !root["media"].is_table())
            root.insert_or_assign("media", toml::table{});
        auto &meta = *root["meta"].as_table();
        auto &media = *root["media"].as_table();

        /* Older files may carry metadata at the top level or under [game];
           the reader prefers those over [meta]/[media], so clear them when an
           edit replaces or removes a field. */
        auto erase_legacy = [&](const char *key) {
            root.erase(key);
            if (auto *game_table = root.get_as<toml::table>("game"))
                game_table->erase(key);
        };

        auto set_string = [&](const char *key) {
            const auto it = form.fields.find(key);
            if (it == form.fields.end())
                return;
            if (it->second.empty())
                meta.erase(key);
            else
                meta.insert_or_assign(key, it->second);
            erase_legacy(key);
        };
        set_string("name");
        set_string("description");
        set_string("category");
        set_string("rating");

        const fs::path media_dir = game_dir / "v2n-media";
        auto erase_media_key = [&](const char *key) {
            media.erase(key);
            erase_legacy(key);
        };
        auto save_single_asset = [&](const char *field, const char *remove_field,
                                     const char *toml_key, const char *alias_key,
                                     const char *base_name) -> bool {
            if (auto remove = form.fields.find(remove_field);
                remove != form.fields.end() && remove->second == "1") {
                erase_media_key(toml_key);
                if (alias_key)
                    erase_media_key(alias_key);
                return true;
            }
            const auto fit = form.files.find(field);
            if (fit == form.files.end() || fit->second.empty())
                return true;
            std::error_code media_ec;
            fs::create_directories(media_dir, media_ec);
            if (media_ec) {
                error_out = "Could not create media directory.";
                return false;
            }
            const auto &upload = fit->second.front();
            const std::string ext = upload.path.extension().string();
            const fs::path dest = media_dir / (std::string(base_name) + ext);
            fs::copy_file(upload.path, dest, fs::copy_options::overwrite_existing, media_ec);
            if (media_ec) {
                error_out = "Could not save uploaded media.";
                return false;
            }
            erase_media_key(toml_key);
            if (alias_key)
                erase_media_key(alias_key);
            media.insert_or_assign(toml_key,
                                   std::string("v2n-media/") + dest.filename().string());
            return true;
        };
        if (!save_single_asset("art", "removeArt", "art", "hero", "art") ||
            !save_single_asset("icon", "removeIcon", "icon", "boxart", "icon"))
            return false;

        std::vector<std::string> shots;
        auto append_shots = [&](const toml::node *node) {
            if (!node)
                return;
            if (const auto *array = node->as_array()) {
                for (const auto &item : *array) {
                    if (auto value = item.value<std::string>())
                        shots.push_back(*value);
                }
            } else if (auto value = node->value<std::string>()) {
                shots.push_back(*value);
            }
        };
        const toml::node *shots_node = root.get("screenshots");
        if (!shots_node)
            shots_node = media.get("screenshots");
        if (!shots_node) {
            if (const auto *game_table = root.get_as<toml::table>("game"))
                shots_node = game_table->get("screenshots");
        }
        append_shots(shots_node);

        if (auto remove = form.fields.find("removeScreenshots");
            remove != form.fields.end()) {
            const auto to_remove = split_lines(remove->second);
            shots.erase(std::remove_if(shots.begin(), shots.end(),
                                       [&](const std::string &shot) {
                                           const std::string name = fs::path(shot).filename().string();
                                           return std::find(to_remove.begin(), to_remove.end(),
                                                            name) != to_remove.end();
                                       }),
                        shots.end());
        }

        if (auto files = form.files.find("screenshots"); files != form.files.end()) {
            std::error_code media_ec;
            fs::create_directories(media_dir, media_ec);
            if (media_ec) {
                error_out = "Could not create media directory.";
                return false;
            }
            size_t index = 1;
            for (const auto &upload : files->second) {
                const std::string ext = upload.path.extension().string();
                fs::path dest;
                for (;;) {
                    dest = media_dir / ("screenshot-" + std::to_string(index++) + ext);
                    std::error_code exists_ec;
                    if (!fs::exists(dest, exists_ec) || exists_ec)
                        break;
                }
                media_ec.clear();
                fs::copy_file(upload.path, dest, fs::copy_options::overwrite_existing, media_ec);
                if (media_ec) {
                    error_out = "Could not save uploaded screenshot.";
                    return false;
                }
                shots.push_back(std::string("v2n-media/") + dest.filename().string());
            }
        }

        erase_legacy("screenshots");
        if (shots.empty()) {
            media.erase("screenshots");
        } else {
            toml::array array;
            for (const auto &shot : shots)
                array.push_back(shot);
            media.insert_or_assign("screenshots", std::move(array));
        }

        if (!write_toml_atomic(toml_path, root, error_out))
            return false;

        std::lock_guard<std::mutex> lock(mutex);
        games_changed = true;
        return true;
    }

    bool delete_game(const std::string &title_id, std::string &error_out)
    {
        if (!is_valid_title_id(title_id)) {
            error_out = "Invalid title ID.";
            return false;
        }
        std::error_code ec;
        const fs::path game_dir = games_path / title_id;
        if (!fs::is_directory(game_dir, ec)) {
            error_out = "Game not found.";
            return false;
        }
        fs::remove_all(game_dir, ec);
        if (ec) {
            error_out = "Could not delete game directory.";
            return false;
        }
        if (!storage_path.empty()) {
            std::error_code save_ec;
            fs::remove_all(storage_path / "savedata" / title_id, save_ec);
        }
        std::lock_guard<std::mutex> lock(mutex);
        games_changed = true;
        return true;
    }

    bool is_busy()
    {
        std::lock_guard<std::mutex> lock(mutex);
        return import_running.load() || pending.has_value();
    }

    bool submit_import(const fs::path &package, const fs::path &license,
                       const fs::path &upload_dir, std::string display_name)
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (import_running.load() || pending.has_value())
            return false;
        pending = PendingImport{ package, license, upload_dir, std::move(display_name) };
        return true;
    }

    void update_active(const std::string &status_text,
                       std::optional<ImportStatus> status = std::nullopt,
                       std::optional<std::string> title = std::nullopt)
    {
        std::lock_guard<std::mutex> lock(mutex);
        for (auto &entry : history) {
            if (entry.id == active_id) {
                if (title.has_value())
                    entry.title = *title;
                entry.status_text = status_text;
                if (status.has_value())
                    entry.status = *status;
                break;
            }
        }
        if (status.has_value())
            active_id = 0;
    }

    void record_failure(const std::string &title, const std::string &message)
    {
        std::lock_guard<std::mutex> lock(mutex);
        history.insert(history.begin(), HistoryEntry{ next_id++, title, message,
                                                      ImportStatus::Failed });
    }

    void begin_import(PendingImport item)
    {
        std::error_code ec;
        fs::create_directories(games_path, ec);
        std::string temp = (games_path / ".v2n-import-XXXXXX").string();
        std::vector<char> buffer(temp.begin(), temp.end());
        buffer.push_back('\0');
        char *path = mkdtemp(buffer.data());
        if (!path) {
            if (!item.upload_dir.empty())
                fs::remove_all(item.upload_dir, ec);
            record_failure(std::move(item.display_name), "Could not create import directory.");
            return;
        }
        stage = path;
        upload_cleanup_dir = item.upload_dir;

        uint64_t id = 0;
        {
            std::lock_guard<std::mutex> lock(mutex);
            id = next_id++;
            active_id = id;
            history.insert(history.begin(),
                           HistoryEntry{ id, item.display_name, "Starting...",
                                         ImportStatus::Running });
        }

        import_running.store(true);
        try {
            worker = std::make_unique<ImportWorker>(item.package.string(),
                                                    item.license.string(), stage.string());
        } catch (const std::exception &) {
            import_running.store(false);
            fs::remove_all(stage, ec);
            stage.clear();
            if (!upload_cleanup_dir.empty()) {
                fs::remove_all(upload_cleanup_dir, ec);
                upload_cleanup_dir.clear();
            }
            update_active("Could not start worker.", ImportStatus::Failed);
        }
    }

    void poll()
    {
        std::optional<PendingImport> next;
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (!worker && pending.has_value()) {
                next = std::move(pending);
                pending.reset();
            }
        }
        if (next.has_value())
            begin_import(std::move(*next));

        if (!worker)
            return;

        ImportEvent event;
        while (worker->try_receive(event)) {
            if (event.kind == ImportEvent::Kind::Progress) {
                update_active(event.text);
                continue;
            }

            worker.reset();
            import_running.store(false);
            std::error_code ec;
            if (!upload_cleanup_dir.empty()) {
                fs::remove_all(upload_cleanup_dir, ec);
                upload_cleanup_dir.clear();
            }
            if (event.result != 0) {
                update_active(event.result < 0 ? "Could not create import log."
                                               : "Import failed. Log: " + (stage / "import.log").string(),
                              ImportStatus::Failed);
                stage.clear();
                return;
            }

            std::string title_id, short_status, error;
            if (!v2n::finalize_staged_title(stage, games_path, title_id, short_status, error)) {
                update_active(error.empty() ? short_status : error, ImportStatus::Failed,
                              title_id.empty() ? std::nullopt
                                               : std::optional<std::string>(title_id));
                return;
            }
            stage.clear();
            {
                std::lock_guard<std::mutex> lock(mutex);
                games_changed = true;
            }
            if (title_id.empty())
                title_id = "Title";
            update_active("Imported", ImportStatus::Success, title_id);
            return;
        }
    }
};

WebService::WebService(std::filesystem::path games_path, std::filesystem::path storage_path)
    : impl_(std::make_unique<Impl>(std::move(games_path), std::move(storage_path)))
{
}

WebService::~WebService() = default;

bool WebService::start(std::string &error_out)
{
    Impl &impl = *impl_;
    WebServer::Callbacks callbacks;
    callbacks.status_json = [&impl] { return impl.status_json(); };
    callbacks.games_json = [&impl] { return impl.games_json(); };
    callbacks.game_asset = [&impl](const std::string &title_id, const std::string &kind,
                                   const std::string &name, fs::path &out_path) {
        return impl.game_asset(title_id, kind, name, out_path);
    };
    callbacks.update_game_meta = [&impl](const std::string &title_id, const MultipartForm &form,
                                         std::string &error) {
        return impl.update_game_meta(title_id, form, error);
    };
    callbacks.delete_game = [&impl](const std::string &title_id, std::string &error) {
        return impl.delete_game(title_id, error);
    };
    callbacks.is_busy = [&impl] { return impl.is_busy(); };
    callbacks.submit_import = [&impl](const fs::path &package, const fs::path &license,
                                      const fs::path &upload_dir, std::string display_name) {
        return impl.submit_import(package, license, upload_dir, std::move(display_name));
    };

    if (!impl.server.start(impl.games_path, std::move(callbacks), 8080)) {
        error_out = impl.server.last_error().empty() ? "Could not start the Web UI server."
                                                     : impl.server.last_error();
        return false;
    }
    return true;
}

void WebService::stop()
{
    impl_->server.stop();
}

void WebService::poll()
{
    impl_->poll();
}

bool WebService::running() const
{
    return impl_->server.running();
}

std::string WebService::url() const
{
    return impl_->server.url();
}

bool WebService::take_games_changed()
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (!impl_->games_changed)
        return false;
    impl_->games_changed = false;
    return true;
}
} // namespace launcher::next
