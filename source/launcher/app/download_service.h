#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "nopaystation.h"

namespace launcher::next
{
struct CatalogUpdate {
    bool ok = false;
    std::string error;
    std::vector<v2n::NpsEntry> entries;
};

struct InstallUpdate {
    bool finished = false;
    bool ok = false;
    bool cancelled = false;
    std::string text;
    std::string error;
    float fraction = -1.0f;
};

/*
 * Runs the shared catalog fetch and download/install pipeline off the UI
 * thread. The owner polls the two queues from its frame update.
 */
class DownloadService
{
  public:
    DownloadService(std::filesystem::path games_path, std::filesystem::path cache_path);
    ~DownloadService();
    DownloadService(const DownloadService &) = delete;
    DownloadService &operator=(const DownloadService &) = delete;

    bool catalog_busy() const;
    void start_catalog(bool force_refresh);
    bool poll_catalog(CatalogUpdate &update);

    bool install_busy() const;
    bool install_extracting() const;
    void cancel_install();
    bool start_install(const v2n::NpsEntry &entry, std::string &error_out);
    bool poll_install(InstallUpdate &update);

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace launcher::next
