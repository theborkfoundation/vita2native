#include "cli.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

#include "args.h"
#include "argparse.h"
#include "nopaystation.h"

namespace
{
namespace fs = std::filesystem;

using utils::ArgumentCheck;
using utils::check_arguments;
using utils::print_search_usage;
using utils::program;

constexpr int default_limit = 50;

struct SearchOptions {
    const char *region = nullptr;
    const char *title_id = nullptr;
    const char *out = nullptr;
    const char *sort = nullptr;
    const char *catalog = nullptr;
    const char *catalog_url = v2n::nps_games_tsv_url;
    int limit = default_limit;
    int refresh = 0;
    int offline = 0;
    int quiet = 0;
    int json = 0;
    int help = 0;
};

std::string upper_ascii(std::string text)
{
    for (char &c : text)
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return text;
}

std::string lower_ascii(std::string text)
{
    for (char &c : text)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

std::string json_escape(const std::string &text)
{
    std::string out;
    out.reserve(text.size() + 8);
    for (unsigned char c : text) {
        switch (c) {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            if (c < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                out += buf;
            } else {
                out.push_back(static_cast<char>(c));
            }
        }
    }
    return out;
}

enum class SortKey {
    Name,
    Size,
    Id,
};

bool parse_sort(const char *value, SortKey &key)
{
    const std::string name = lower_ascii(value ? value : "name");
    if (name == "name") {
        key = SortKey::Name;
        return true;
    }
    if (name == "size") {
        key = SortKey::Size;
        return true;
    }
    if (name == "id") {
        key = SortKey::Id;
        return true;
    }
    return false;
}

// The catalog sorts by folded name already, so the default order needs no work;
// size is most useful largest-first with unknown sizes last.
void sort_rows(std::vector<size_t> &rows, const std::vector<v2n::NpsEntry> &entries, SortKey key)
{
    if (key == SortKey::Name)
        return;

    std::stable_sort(rows.begin(), rows.end(), [&](size_t a, size_t b) {
        const v2n::NpsEntry &ea = entries[a];
        const v2n::NpsEntry &eb = entries[b];
        if (key == SortKey::Size) {
            if (ea.file_size != eb.file_size)
                return ea.file_size > eb.file_size;
        } else if (ea.title_id != eb.title_id) {
            return ea.title_id < eb.title_id;
        }
        if (ea.title_id != eb.title_id)
            return ea.title_id < eb.title_id;
        return ea.region < eb.region;
    });
}

bool parse_args(int argc, char **argv, SearchOptions &opts, std::string &query, int &exit_code)
{
    exit_code = 2;
    struct argparse_option options[] = {
        OPT_STRING(0, "region", &opts.region, "region filter", nullptr, 0, 0),
        OPT_STRING(0, "title-id", &opts.title_id, "exact title ID", nullptr, 0, 0),
        OPT_STRING(0, "out", &opts.out, "mark titles installed under this directory", nullptr, 0,
                   0),
        OPT_STRING(0, "sort", &opts.sort, "name, size or id", nullptr, 0, 0),
        OPT_INTEGER(0, "limit", &opts.limit, "maximum matches to print", nullptr, 0, 0),
        OPT_STRING(0, "catalog", &opts.catalog, "catalog cache file", nullptr, 0, 0),
        OPT_STRING(0, "catalog-url", &opts.catalog_url, "override the catalog URL", nullptr, 0, 0),
        OPT_BOOLEAN(0, "refresh", &opts.refresh, "re-download the catalog", nullptr, 0, OPT_NONEG),
        OPT_BOOLEAN(0, "offline", &opts.offline, "never fetch; require a cache", nullptr, 0,
                    OPT_NONEG),
        OPT_BOOLEAN('q', "quiet", &opts.quiet, "suppress the summary and warnings", nullptr, 0,
                    OPT_NONEG),
        OPT_BOOLEAN(0, "json", &opts.json, "machine-readable results on stdout", nullptr, 0,
                    OPT_NONEG),
        OPT_BOOLEAN('h', "help", &opts.help, "show this text", nullptr, 0, OPT_NONEG),
        OPT_END(),
    };

    ArgumentCheck check;
    std::string error;
    if (!check_arguments(argc, argv, options, check, error)) {
        std::fprintf(stderr, "%s search: %s\n", program, error.c_str());
        std::fprintf(stderr, "Try '%s search --help'.\n", program);
        return false;
    }
    if (check.help) {
        print_search_usage();
        exit_code = 0;
        return false;
    }

    // argparse moves the positional arguments to the front of argv, so the term
    // count is the only thing to validate before parsing.
    const int positional_count = check.positional_count;
    struct argparse parser;
    argparse_init(&parser, options, nullptr, 0);
    argparse_parse(&parser, argc, const_cast<const char **>(argv));

    query.clear();
    for (int i = 0; i < positional_count; ++i) {
        if (!query.empty())
            query.push_back(' ');
        query += argv[i];
    }

    if ((opts.region && opts.region[0] == '\0') || (opts.title_id && opts.title_id[0] == '\0') ||
        (opts.out && opts.out[0] == '\0') || (opts.catalog && opts.catalog[0] == '\0') ||
        opts.catalog_url[0] == '\0') {
        std::fprintf(stderr, "%s search: option values must not be empty\n", program);
        return false;
    }
    if (opts.limit < 0) {
        std::fprintf(stderr, "%s search: --limit must not be negative\n", program);
        return false;
    }
    return true;
}

// Region names come from the catalog, so an unknown one is a usage error rather
// than an empty result that looks like "no such title".
bool validate_region(const char *requested, const std::vector<v2n::NpsEntry> &entries,
                     std::string &region)
{
    region.clear();
    if (!requested)
        return true;

    region = upper_ascii(requested);
    if (region == "ALL") {
        region.clear();
        return true;
    }

    std::vector<std::string> known;
    for (const auto &entry : entries) {
        if (entry.region == region)
            return true;
        if (std::find(known.begin(), known.end(), entry.region) == known.end())
            known.push_back(entry.region);
    }
    std::sort(known.begin(), known.end());

    std::string list;
    for (const auto &name : known) {
        if (!list.empty())
            list += ", ";
        list += name;
    }
    std::fprintf(stderr, "%s search: unknown region '%s' (catalog has: %s, ALL)\n", program,
                 region.c_str(), list.c_str());
    return false;
}

void print_table(const std::vector<size_t> &rows, const std::vector<v2n::NpsEntry> &entries,
                 const std::vector<bool> &installed, bool show_installed, size_t shown)
{
    size_t id_width = std::strlen("TITLE ID");
    size_t region_width = std::strlen("REGION");
    size_t size_width = std::strlen("SIZE");
    size_t name_width = std::strlen("NAME");

    std::vector<std::string> sizes(shown);
    for (size_t i = 0; i < shown; ++i) {
        const v2n::NpsEntry &entry = entries[rows[i]];
        sizes[i] = v2n::format_byte_size(entry.file_size);
        id_width = std::max(id_width, entry.title_id.size());
        region_width = std::max(region_width, entry.region.size());
        size_width = std::max(size_width, sizes[i].size());
        name_width = std::max(name_width, entry.name.size());
    }

    std::printf("%-*s  %-*s  %-*s  %-*s", static_cast<int>(id_width), "TITLE ID",
                static_cast<int>(region_width), "REGION", static_cast<int>(size_width), "SIZE",
                static_cast<int>(show_installed ? name_width : 0), "NAME");
    if (show_installed)
        std::printf("  INSTALLED");
    std::putchar('\n');
    for (size_t i = 0; i < shown; ++i) {
        const v2n::NpsEntry &entry = entries[rows[i]];
        std::printf("%-*s  %-*s  %-*s  %s", static_cast<int>(id_width), entry.title_id.c_str(),
                    static_cast<int>(region_width), entry.region.c_str(),
                    static_cast<int>(size_width), sizes[i].c_str(), entry.name.c_str());
        if (show_installed)
            std::printf("%*s  %s", static_cast<int>(name_width - entry.name.size()), "",
                        installed[rows[i]] ? "yes" : "no");
        std::putchar('\n');
    }
}

void print_json(const std::string &query, const std::vector<size_t> &rows,
                const std::vector<v2n::NpsEntry> &entries, const std::vector<bool> &installed,
                bool show_installed, size_t shown, size_t catalog_size)
{
    std::printf("{\"query\":\"%s\",\"catalog\":%zu,\"matches\":%zu,\"shown\":%zu,\"results\":[",
                json_escape(query).c_str(), catalog_size, rows.size(), shown);
    for (size_t i = 0; i < shown; ++i) {
        const v2n::NpsEntry &entry = entries[rows[i]];
        std::printf("%s{\"titleId\":\"%s\",\"region\":\"%s\",\"name\":\"%s\",\"bytes\":%llu,"
                    "\"sha256\":\"%s\"",
                    i ? "," : "", json_escape(entry.title_id).c_str(),
                    json_escape(entry.region).c_str(), json_escape(entry.name).c_str(),
                    static_cast<unsigned long long>(entry.file_size),
                    entry.sha256.empty() ? "unavailable" : "ok");
        if (show_installed)
            std::printf(",\"installed\":%s", installed[rows[i]] ? "true" : "false");
        std::putchar('}');
    }
    std::printf("]}\n");
}
} // namespace

int utils::cmd_search(int argc, char **argv)
{
    SearchOptions opts;
    std::string query;
    int exit_code = 2;
    if (!parse_args(argc, argv, opts, query, exit_code))
        return exit_code;

    SortKey sort_key = SortKey::Name;
    if (!parse_sort(opts.sort, sort_key)) {
        std::fprintf(stderr, "%s search: unknown --sort '%s' (use name, size or id)\n", program,
                     opts.sort);
        return 2;
    }

    const bool quiet = opts.quiet != 0;

    v2n::CatalogFetchOptions fetch;
    fetch.url = opts.catalog_url;
    fetch.cache_path = opts.catalog ? fs::path(opts.catalog) : v2n::default_nps_cache_path();
    fetch.force_refresh = opts.refresh != 0;
    fetch.offline = opts.offline != 0;

    v2n::CatalogFetchResult fetch_result;
    std::vector<v2n::NpsEntry> entries;
    if (!v2n::fetch_catalog(fetch, entries, fetch_result)) {
        std::fprintf(stderr, "%s search: %s\n", program,
                     fetch_result.error.empty() ? "could not load the catalog."
                                                : fetch_result.error.c_str());
        return 1;
    }
    if (!fetch_result.error.empty() && !quiet)
        std::fprintf(stderr, "%s search: warning: %s\n", program, fetch_result.error.c_str());

    std::string region;
    if (!validate_region(opts.region, entries, region))
        return 2;

    std::vector<size_t> rows;
    for (size_t index : v2n::filter_nps_entries(entries, region, query)) {
        if (opts.title_id && entries[index].title_id != opts.title_id)
            continue;
        rows.push_back(index);
    }
    sort_rows(rows, entries, sort_key);

    std::vector<bool> installed;
    if (opts.out) {
        installed.resize(entries.size(), false);
        std::error_code ec;
        for (size_t index : rows)
            installed[index] = fs::is_directory(fs::path(opts.out) / entries[index].title_id, ec);
    }

    const size_t limit = opts.limit > 0 ? static_cast<size_t>(opts.limit) : rows.size();
    const size_t shown = std::min(limit, rows.size());

    if (rows.empty()) {
        // JSON stays parseable even when nothing matched; the exit code carries
        // the difference between "no matches" and a failure.
        if (opts.json != 0)
            print_json(query, rows, entries, installed, opts.out != nullptr, 0, entries.size());
        if (query.empty() && !opts.title_id)
            std::fprintf(stderr, "%s search: the catalog has no titles.\n", program);
        else if (opts.title_id && query.empty())
            std::fprintf(stderr, "%s search: %s is not in the catalog.\n", program, opts.title_id);
        else
            std::fprintf(stderr, "%s search: no matches for \"%s\"%s.\n", program, query.c_str(),
                         opts.title_id ? " with that title ID" : "");
        return 5;
    }

    if (opts.json != 0)
        print_json(query, rows, entries, installed, opts.out != nullptr, shown, entries.size());
    else
        print_table(rows, entries, installed, opts.out != nullptr, shown);

    // The summary is part of the human result, so it goes to stdout: a redirect
    // that drops stderr must not hide a truncated listing. JSON already carries
    // the counts, so it never gets one.
    if (!quiet && opts.json == 0) {
        const char *number = rows.size() == 1 ? "match" : "matches";
        std::string subject;
        if (!query.empty())
            subject = " for \"" + query + "\"";
        else if (opts.title_id)
            subject = std::string(" for ") + opts.title_id;

        if (shown < rows.size())
            std::printf("Showing %zu of %zu %s%s (catalog: %zu entries).\n", shown, rows.size(),
                        number, subject.c_str(), entries.size());
        else
            std::printf("%zu %s%s of %zu catalog entries.\n", rows.size(), number, subject.c_str(),
                        entries.size());
    }

    return 0;
}
