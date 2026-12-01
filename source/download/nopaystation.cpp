#include "nopaystation.h"
#include "http_client.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <system_error>

namespace v2n
{
namespace fs = std::filesystem;

namespace
{
std::string to_lower_ascii(std::string s)
{
    for (char &c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool valid_title_id(const std::string &id)
{
    if (id.empty() || id.size() > 64 || id == "." || id == "..")
        return false;
    for (unsigned char c : id) {
        if (c == '/' || c == '\\' || c < 0x20)
            return false;
    }
    return true;
}

bool is_hex64(const std::string &s)
{
    if (s.size() != 64)
        return false;
    for (unsigned char c : s) {
        if (!std::isxdigit(c))
            return false;
    }
    return true;
}

std::vector<std::string> split_tabs(const std::string &line)
{
    std::vector<std::string> cols;
    size_t start = 0;
    while (true) {
        const size_t tab = line.find('\t', start);
        if (tab == std::string::npos) {
            cols.push_back(line.substr(start));
            break;
        }
        cols.push_back(line.substr(start, tab - start));
        start = tab + 1;
    }
    return cols;
}

std::vector<std::string> split_terms(const std::string &query)
{
    std::vector<std::string> terms;
    std::string current;
    for (unsigned char c : query) {
        if (std::isspace(c)) {
            if (!current.empty()) {
                terms.push_back(std::move(current));
                current.clear();
            }
        } else {
            current.push_back(static_cast<char>(std::tolower(c)));
        }
    }
    if (!current.empty())
        terms.push_back(std::move(current));
    return terms;
}

bool contains_ci(const std::string &haystack, const std::string &lower_needle)
{
    if (lower_needle.empty())
        return true;
    auto it = std::search(
        haystack.begin(), haystack.end(), lower_needle.begin(), lower_needle.end(),
        [](unsigned char a, unsigned char b) { return std::tolower(a) == b; });
    return it != haystack.end();
}
} // namespace

std::vector<NpsEntry> parse_nps_tsv(const std::string &tsv_text)
{
    std::vector<NpsEntry> entries;
    size_t pos = 0;
    if (tsv_text.size() >= 3 && static_cast<unsigned char>(tsv_text[0]) == 0xEF &&
        static_cast<unsigned char>(tsv_text[1]) == 0xBB &&
        static_cast<unsigned char>(tsv_text[2]) == 0xBF) {
        pos = 3;
    }

    bool first_line = true;
    while (pos < tsv_text.size()) {
        size_t nl = tsv_text.find('\n', pos);
        if (nl == std::string::npos)
            nl = tsv_text.size();
        std::string line = tsv_text.substr(pos, nl - pos);
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        pos = nl + 1;

        if (line.empty())
            continue;
        auto cols = split_tabs(line);
        if (first_line) {
            first_line = false;
            if (!cols.empty() && cols[0] == "Title ID")
                continue;
        }
        if (cols.size() < 5)
            continue;

        const std::string &title_id = cols[0];
        const std::string &pkg = cols[3];
        const std::string &zrif = cols[4];
        if (!valid_title_id(title_id) || cols[2].empty())
            continue;
        if (pkg.rfind("http://", 0) != 0 && pkg.rfind("https://", 0) != 0)
            continue;
        if (zrif.empty() || zrif == "MISSING")
            continue;

        NpsEntry entry;
        entry.title_id = title_id;
        entry.region = cols[1].empty() ? "UNKNOWN" : cols[1];
        entry.name = cols[2];
        entry.pkg_url = pkg;
        entry.zrif = zrif;
        if (cols.size() > 8 && !cols[8].empty()) {
            char *end = nullptr;
            const unsigned long long sz = std::strtoull(cols[8].c_str(), &end, 10);
            if (end && *end == '\0')
                entry.file_size = static_cast<uint64_t>(sz);
        }
        if (cols.size() > 9 && is_hex64(cols[9]))
            entry.sha256 = to_lower_ascii(cols[9]);

        entries.push_back(std::move(entry));
    }

    std::sort(entries.begin(), entries.end(), [](const NpsEntry &a, const NpsEntry &b) {
        const std::string na = to_lower_ascii(a.name);
        const std::string nb = to_lower_ascii(b.name);
        if (na != nb)
            return na < nb;
        if (a.title_id != b.title_id)
            return a.title_id < b.title_id;
        return a.region < b.region;
    });
    return entries;
}

bool load_nps_cache(const fs::path &cache_path, std::vector<NpsEntry> &entries_out)
{
    entries_out.clear();
    std::error_code ec;
    if (!fs::is_regular_file(cache_path, ec))
        return false;
    std::ifstream in(cache_path, std::ios::binary);
    if (!in)
        return false;
    std::ostringstream oss;
    oss << in.rdbuf();
    if (!in && !in.eof())
        return false;
    entries_out = parse_nps_tsv(oss.str());
    return !entries_out.empty();
}

bool save_nps_cache(const fs::path &cache_path, const std::string &tsv_text, std::string &error_out)
{
    error_out.clear();
    std::error_code ec;
    if (cache_path.has_parent_path()) {
        fs::create_directories(cache_path.parent_path(), ec);
        if (ec) {
            error_out = "Could not create catalog cache directory: " + ec.message();
            return false;
        }
    }

    const fs::path tmp = cache_path.string() + ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) {
            error_out = "Could not write catalog cache file.";
            return false;
        }
        out.write(tsv_text.data(), static_cast<std::streamsize>(tsv_text.size()));
        out.flush();
        if (!out) {
            error_out = "Failed writing catalog cache.";
            out.close();
            fs::remove(tmp, ec);
            return false;
        }
    }
    fs::rename(tmp, cache_path, ec);
    if (ec) {
        error_out = "Could not finalize catalog cache: " + ec.message();
        fs::remove(tmp, ec);
        return false;
    }
    return true;
}

bool fetch_catalog(const CatalogFetchOptions &options, std::vector<NpsEntry> &entries_out,
                   CatalogFetchResult &result, const std::atomic<bool> *cancel)
{
    entries_out.clear();
    result = CatalogFetchResult{};

    if (options.offline) {
        if (load_nps_cache(options.cache_path, entries_out)) {
            result.ok = true;
            result.used_cache = true;
        } else {
            result.error = "No cached catalog available.";
        }
        return result.ok;
    }

    if (!options.force_refresh && load_nps_cache(options.cache_path, entries_out)) {
        result.ok = true;
        result.used_cache = true;
        return true;
    }

    std::string body;
    std::string err;
    if (!http_get_to_memory(options.url, body, err, cancel)) {
        if (load_nps_cache(options.cache_path, entries_out)) {
            result.ok = true;
            result.used_cache = true;
            result.error = "Using cached catalog (" + err + ")";
        } else {
            result.error = err.empty() ? "Could not download PSV_GAMES.tsv." : err;
        }
        return result.ok;
    }

    entries_out = parse_nps_tsv(body);
    if (entries_out.empty()) {
        if (load_nps_cache(options.cache_path, entries_out)) {
            result.ok = true;
            result.used_cache = true;
            result.error = "Downloaded catalog empty; using cache.";
        } else {
            result.error = "No valid PSV games found in PSV_GAMES.tsv.";
        }
        return result.ok;
    }

    std::string cache_err;
    save_nps_cache(options.cache_path, body, cache_err);
    result.ok = true;
    return true;
}

std::vector<size_t> filter_nps_entries(const std::vector<NpsEntry> &entries,
                                       const std::string &region_filter, const std::string &query){
    std::vector<size_t> out;
    const bool filter_region = !region_filter.empty() && region_filter != "ALL";
    const auto terms = split_terms(query);
    out.reserve(entries.size());

    for (size_t i = 0; i < entries.size(); ++i) {
        const auto &e = entries[i];
        if (filter_region && e.region != region_filter)
            continue;
        bool match = true;
        for (const auto &term : terms) {
            if (!contains_ci(e.name, term) && !contains_ci(e.title_id, term)) {
                match = false;
                break;
            }
        }
        if (match)
            out.push_back(i);
    }
    return out;
}

fs::path default_nps_cache_path()
{
    if (const char *xdg = std::getenv("XDG_CACHE_HOME"); xdg && *xdg)
        return fs::path(xdg) / "v2n-utils" / "PSV_GAMES.tsv";
    if (const char *home = std::getenv("HOME"); home && *home)
        return fs::path(home) / ".cache" / "v2n-utils" / "PSV_GAMES.tsv";
    return fs::path("PSV_GAMES.tsv");
}

std::string format_byte_size(uint64_t bytes)
{
    if (bytes == 0)
        return "Unknown size";
    char buf[32];
    if (bytes >= (1ULL << 30)) {
        std::snprintf(buf, sizeof(buf), "%.2f GB", static_cast<double>(bytes) / (1ULL << 30));
    } else if (bytes >= (1ULL << 20)) {
        std::snprintf(buf, sizeof(buf), "%.1f MB", static_cast<double>(bytes) / (1ULL << 20));
    } else if (bytes >= (1ULL << 10)) {
        std::snprintf(buf, sizeof(buf), "%.0f KB", static_cast<double>(bytes) / (1ULL << 10));
    } else {
        std::snprintf(buf, sizeof(buf), "%llu B", static_cast<unsigned long long>(bytes));
    }
    return buf;
}
} // namespace v2n
