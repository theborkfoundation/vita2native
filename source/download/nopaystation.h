#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace v2n
{
inline constexpr const char *nps_games_tsv_url = "https://nopaystation.com/tsv/PSV_GAMES.tsv";

struct NpsEntry {
    std::string title_id;
    std::string region;
    std::string name;
    std::string pkg_url;
    std::string zrif;
    std::string sha256;
    uint64_t file_size = 0;
};

std::vector<NpsEntry> parse_nps_tsv(const std::string &tsv_text);

bool load_nps_cache(const std::filesystem::path &cache_path, std::vector<NpsEntry> &entries_out);

bool save_nps_cache(const std::filesystem::path &cache_path, const std::string &tsv_text,
                    std::string &error_out);

// Where the shared catalog cache lives: $XDG_CACHE_HOME/v2n-utils/PSV_GAMES.tsv,
// otherwise $HOME/.cache/v2n-utils/PSV_GAMES.tsv, otherwise a bare file name.
std::filesystem::path default_nps_cache_path();

struct CatalogFetchOptions {
    std::string url = nps_games_tsv_url;
    std::filesystem::path cache_path;
    bool force_refresh = false;
    bool offline = false;
};

struct CatalogFetchResult {
    bool ok = false;
    bool used_cache = false;
    // Warning text when ok && used_cache, failure text otherwise.
    std::string error;
};

// Fetches the catalog, falling back to the cached TSV. Shared by the launcher
// and v2n-utils; the caller supplies its own cache path and cancellation flag.
bool fetch_catalog(const CatalogFetchOptions &options, std::vector<NpsEntry> &entries_out,
                   CatalogFetchResult &result, const std::atomic<bool> *cancel = nullptr);

std::vector<size_t> filter_nps_entries(const std::vector<NpsEntry> &entries,
                                       const std::string &region_filter, const std::string &query);

std::string format_byte_size(uint64_t bytes);
} // namespace v2n
