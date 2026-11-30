#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace launcher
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

std::vector<size_t> filter_nps_entries(const std::vector<NpsEntry> &entries,
                                       const std::string &region_filter, const std::string &query);

std::string format_byte_size(uint64_t bytes);
} // namespace launcher
