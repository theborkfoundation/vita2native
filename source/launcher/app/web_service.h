#pragma once

#include <filesystem>
#include <memory>
#include <string>

namespace launcher::next
{
/*
 * Browser control surface: serves the embedded Web UI and runs package imports
 * submitted from it. The launcher polls this object; the HTTP callbacks may run
 * on server threads.
 */
class WebService
{
  public:
    WebService(std::filesystem::path games_path, std::filesystem::path storage_path);
    ~WebService();
    WebService(const WebService &) = delete;
    WebService &operator=(const WebService &) = delete;

    bool start(std::string &error_out);
    void stop();
    void poll();
    bool running() const;
    std::string url() const;
    bool take_games_changed();

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace launcher::next
