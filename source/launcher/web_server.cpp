#include "web_server.h"

#include "web_app_js.h"
#include "web_index_html.h"
#include "web_style_css.h"

#include <arpa/inet.h>
#include <httplib.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <nlohmann/json.hpp>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <thread>
#include <vector>

namespace launcher
{
namespace
{
std::string detect_lan_ipv4()
{
    struct ifaddrs *ifaddr = nullptr;
    if (getifaddrs(&ifaddr) != 0)
        return "127.0.0.1";

    std::string fallback_link_local;
    std::string best;

    for (struct ifaddrs *ifa = ifaddr; ifa != nullptr; ifa = ifa->ifa_next) {
        if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET)
            continue;
        if (!(ifa->ifa_flags & IFF_UP) || (ifa->ifa_flags & IFF_LOOPBACK))
            continue;
        char buf[INET_ADDRSTRLEN]{};
        const auto *sa = reinterpret_cast<const struct sockaddr_in *>(ifa->ifa_addr);
        if (!inet_ntop(AF_INET, &sa->sin_addr, buf, sizeof(buf)))
            continue;
        std::string ip(buf);
        if (ip.rfind("169.254.", 0) == 0) {
            if (fallback_link_local.empty())
                fallback_link_local = ip;
        } else {
            best = ip;
            break;
        }
    }
    freeifaddrs(ifaddr);
    if (!best.empty())
        return best;
    if (!fallback_link_local.empty())
        return fallback_link_local;
    return "127.0.0.1";
}

void send_json_error(httplib::Response &res, int status, const std::string &msg)
{
    res.status = status;
    res.set_content(nlohmann::json({ { "error", msg } }).dump(), "application/json; charset=utf-8");
}

bool stream_multipart_request(const httplib::Request &req, const httplib::ContentReader &reader,
                              const std::filesystem::path &staging_root, MultipartForm &form,
                              std::string &error_out)
{
    if (!req.is_multipart_form_data()) {
        error_out = "Expected multipart/form-data.";
        return false;
    }

    std::error_code ec;
    std::filesystem::create_directories(staging_root, ec);
    if (ec) {
        error_out = "Could not prepare upload staging directory.";
        return false;
    }

    std::string tmpl = (staging_root / ".v2n-web-XXXXXX").string();
    std::vector<char> tmpl_buf(tmpl.begin(), tmpl.end());
    tmpl_buf.push_back('\0');
    char *dir_ptr = mkdtemp(tmpl_buf.data());
    if (!dir_ptr) {
        error_out = "Could not create temporary upload directory.";
        return false;
    }
    form.upload_dir = dir_ptr;
    auto cleanup = [&] {
        std::error_code rm_ec;
        std::filesystem::remove_all(form.upload_dir, rm_ec);
        form.upload_dir.clear();
    };

    enum class PartKind { None, File, Field };
    PartKind kind = PartKind::None;
    std::string cur_field;
    std::string cur_filename;
    std::filesystem::path cur_path;
    std::FILE *cur_file = nullptr;
    size_t cur_written = 0;
    std::string cur_value;
    int file_counter = 0;
    bool io_error = false;
    constexpr size_t kMaxFieldBytes = 65536;

    auto finish_part = [&] {
        if (kind == PartKind::File) {
            if (cur_file) {
                std::fclose(cur_file);
                cur_file = nullptr;
            }
            if (!io_error && cur_written > 0)
                form.files[cur_field].push_back({ cur_path, cur_filename });
        } else if (kind == PartKind::Field && !io_error) {
            form.fields[cur_field] = std::move(cur_value);
        }
        kind = PartKind::None;
        cur_field.clear();
        cur_filename.clear();
        cur_path.clear();
        cur_value.clear();
        cur_written = 0;
    };

    const bool parsed = reader(
        [&](const httplib::FormData &part) {
            finish_part();
            cur_field = part.name;
            if (!part.filename.empty()) {
                kind = PartKind::File;
                cur_filename = std::filesystem::path(part.filename).filename().string();
                const std::string ext = std::filesystem::path(cur_filename).extension().string();
                cur_path = form.upload_dir / ("upload_" + std::to_string(file_counter++) + ext);
                cur_file = std::fopen(cur_path.c_str(), "wb");
                if (!cur_file) {
                    io_error = true;
                    return false;
                }
            } else {
                kind = PartKind::Field;
            }
            return true;
        },
        [&](const char *data, size_t len) {
            if (kind == PartKind::File) {
                if (!cur_file || std::fwrite(data, 1, len, cur_file) != len) {
                    io_error = true;
                    return false;
                }
                cur_written += len;
                return true;
            }
            if (kind == PartKind::Field) {
                if (cur_value.size() + len > kMaxFieldBytes) {
                    io_error = true;
                    return false;
                }
                cur_value.append(data, len);
                return true;
            }
            return true;
        });

    finish_part();
    if (!parsed || io_error) {
        cleanup();
        error_out = "Failed reading multipart upload.";
        return false;
    }
    return true;
}
} // namespace

struct WebServer::Impl {
    httplib::Server server;
    std::filesystem::path staging_root;
    Callbacks callbacks;
    std::atomic<bool> running{ false };
    std::thread thread;
};

WebServer::WebServer() = default;

WebServer::~WebServer()
{
    stop();
}

bool WebServer::running() const
{
    return impl_ && impl_->running.load();
}

bool WebServer::start(const std::filesystem::path &staging_root, Callbacks callbacks,
                      uint16_t preferred_port)
{
    stop();
    last_error_.clear();

    auto impl = std::make_unique<Impl>();
    impl->staging_root = staging_root;
    impl->callbacks = std::move(callbacks);

    httplib::Server &svr = impl->server;
    svr.set_payload_max_length((std::numeric_limits<size_t>::max)());
    svr.set_read_timeout(15, 0);
    svr.set_write_timeout(15, 0);
    svr.set_default_headers({ { "Cache-Control", "no-store" } });
    svr.set_file_extension_and_mimetype_mapping("webp", "image/webp");

    auto *raw_impl = impl.get();

    auto serve_asset_bytes = [](const unsigned char *bytes, size_t len, const char *mime) {
        return [bytes, len, mime](const httplib::Request &, httplib::Response &res) {
            res.set_content(reinterpret_cast<const char *>(bytes), len, mime);
        };
    };
    svr.Get("/", serve_asset_bytes(web_index_html, sizeof(web_index_html), "text/html; charset=utf-8"));
    svr.Get("/index.html",
            serve_asset_bytes(web_index_html, sizeof(web_index_html), "text/html; charset=utf-8"));
    svr.Get("/style.css",
            serve_asset_bytes(web_style_css, sizeof(web_style_css), "text/css; charset=utf-8"));
    svr.Get("/app.js",
            serve_asset_bytes(web_app_js, sizeof(web_app_js), "application/javascript; charset=utf-8"));

    svr.Get("/api/status", [raw_impl](const httplib::Request &, httplib::Response &res) {
        const std::string json = raw_impl->callbacks.status_json
                                     ? raw_impl->callbacks.status_json()
                                     : "{\"busy\":false,\"history\":[]}";
        res.set_content(json, "application/json; charset=utf-8");
    });

    svr.Get("/api/games", [raw_impl](const httplib::Request &, httplib::Response &res) {
        const std::string json =
            raw_impl->callbacks.games_json ? raw_impl->callbacks.games_json() : "[]";
        res.set_content(json, "application/json; charset=utf-8");
    });

    svr.Get(R"(/api/games/([^/]+)/asset)", [raw_impl](const httplib::Request &req,
                                                      httplib::Response &res) {
        const std::string title_id = req.matches[1];
        const std::string kind = req.get_param_value("kind");
        const std::string name = req.get_param_value("name");
        std::filesystem::path asset_path;
        if (raw_impl->callbacks.game_asset && !kind.empty() &&
            raw_impl->callbacks.game_asset(title_id, kind, name, asset_path)) {
            res.set_file_content(asset_path.string());
        } else {
            send_json_error(res, 404, "Asset not found.");
        }
    });

    svr.Delete(R"(/api/games/([^/]+))", [raw_impl](const httplib::Request &req,
                                                   httplib::Response &res) {
        const std::string title_id = req.matches[1];
        std::string err;
        if (raw_impl->callbacks.delete_game && raw_impl->callbacks.delete_game(title_id, err)) {
            res.set_content(nlohmann::json({ { "ok", true } }).dump(),
                            "application/json; charset=utf-8");
        } else {
            send_json_error(res, 400, err.empty() ? "Could not delete game." : err);
        }
    });

    svr.Post("/api/import", [raw_impl](const httplib::Request &req, httplib::Response &res,
                                       const httplib::ContentReader &reader) {
        if (raw_impl->callbacks.is_busy && raw_impl->callbacks.is_busy()) {
            send_json_error(res, 409, "An import is already in progress.");
            return;
        }
        MultipartForm form;
        std::string parse_err;
        if (!stream_multipart_request(req, reader, raw_impl->staging_root, form, parse_err)) {
            send_json_error(res, 400, parse_err);
            return;
        }
        auto cleanup_form = [&] {
            if (!form.upload_dir.empty()) {
                std::error_code rm_ec;
                std::filesystem::remove_all(form.upload_dir, rm_ec);
            }
        };

        const auto pkg_it = form.files.find("pkg");
        auto lic_it = form.files.find("license");
        if (lic_it == form.files.end())
            lic_it = form.files.find("work_bin");

        if (pkg_it == form.files.end() || pkg_it->second.empty() || lic_it == form.files.end() ||
            lic_it->second.empty()) {
            cleanup_form();
            send_json_error(res, 400, "Both a .pkg file and work.bin file are required.");
            return;
        }
        const auto &pkg_file = pkg_it->second.front();
        const auto &lic_file = lic_it->second.front();
        const std::string display_name =
            pkg_file.filename.empty() ? "Web package" : pkg_file.filename;

        if (!raw_impl->callbacks.submit_import ||
            !raw_impl->callbacks.submit_import(pkg_file.path, lic_file.path, form.upload_dir,
                                               display_name)) {
            cleanup_form();
            send_json_error(res, 409, "An import is already in progress.");
            return;
        }
        res.status = 202;
        res.set_content(nlohmann::json({ { "ok", true } }).dump(),
                        "application/json; charset=utf-8");
    });

    svr.Post(R"(/api/games/([^/]+)/meta)",
             [raw_impl](const httplib::Request &req, httplib::Response &res,
                        const httplib::ContentReader &reader) {
                 MultipartForm form;
                 std::string parse_err;
                 if (!stream_multipart_request(req, reader, raw_impl->staging_root, form,
                                               parse_err)) {
                     send_json_error(res, 400, parse_err);
                     return;
                 }
                 const std::string title_id = req.matches[1];
                 std::string meta_err;
                 const bool ok = raw_impl->callbacks.update_game_meta &&
                                 raw_impl->callbacks.update_game_meta(title_id, form, meta_err);
                 if (!form.upload_dir.empty()) {
                     std::error_code rm_ec;
                     std::filesystem::remove_all(form.upload_dir, rm_ec);
                 }
                 if (!ok) {
                     send_json_error(res, 400,
                                     meta_err.empty() ? "Could not update metadata." : meta_err);
                     return;
                 }
                 res.set_content(nlohmann::json({ { "ok", true } }).dump(),
                                 "application/json; charset=utf-8");
             });

    svr.set_error_handler([](const httplib::Request &, httplib::Response &res) {
        if (res.body.empty())
            send_json_error(res, res.status > 0 ? res.status : 404, "Not found.");
    });

    int bound_port = -1;
    if (preferred_port != 0 && svr.bind_to_port("0.0.0.0", preferred_port)) {
        bound_port = preferred_port;
    } else {
        bound_port = svr.bind_to_any_port("0.0.0.0");
    }
    if (bound_port <= 0) {
        last_error_ = "Could not bind web server port.";
        return false;
    }

    url_ = "http://" + detect_lan_ipv4() + ":" + std::to_string(bound_port);
    impl->running.store(true);
    try {
        impl->thread = std::thread([raw_impl] {
            raw_impl->server.listen_after_bind();
            raw_impl->running.store(false);
        });
    } catch (...) {
        impl->running.store(false);
        svr.stop();
        last_error_ = "Could not start web server thread.";
        url_.clear();
        return false;
    }
    svr.wait_until_ready();
    impl_ = std::move(impl);
    return true;
}

void WebServer::stop()
{
    if (!impl_)
        return;
    impl_->server.stop();
    if (impl_->thread.joinable())
        impl_->thread.join();
    impl_->running.store(false);
    impl_.reset();
    url_.clear();
}

} // namespace launcher
