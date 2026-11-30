#include "cli.h"

#include <atomic>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <system_error>
#include <unistd.h>
#include <vector>

#include "args.h"
#include "argparse.h"
#include "install.h"
#include "nopaystation.h"

namespace
{
namespace fs = std::filesystem;

using utils::ArgumentCheck;
using utils::check_arguments;
using utils::print_download_usage;
using utils::program;

std::atomic<bool> g_cancel{ false };
volatile std::sig_atomic_t g_signals = 0;

extern "C" void handle_signal(int signal_number)
{
    // A second signal terminates: extraction cannot be cancelled cleanly.
    if (g_signals) {
        std::signal(signal_number, SIG_DFL);
        std::raise(signal_number);
        return;
    }
    g_signals = 1;
    g_cancel.store(true);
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

std::string default_cache_path()
{
    if (const char *xdg = std::getenv("XDG_CACHE_HOME"); xdg && *xdg)
        return std::string(xdg) + "/v2n-utils/PSV_GAMES.tsv";
    if (const char *home = std::getenv("HOME"); home && *home)
        return std::string(home) + "/.cache/v2n-utils/PSV_GAMES.tsv";
    return "PSV_GAMES.tsv";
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

// Interactive terminals get a single rewritten line; pipes get one line per
// stage so logs stay readable.
class ProgressLine {
  public:
    explicit ProgressLine(bool quiet)
        : enabled_(!quiet), tty_(isatty(STDERR_FILENO) != 0)
    {
    }

    void update(const v2n::InstallProgress &progress)
    {
        if (!enabled_)
            return;
        if (tty_) {
            if (progress.stage != stage_) {
                if (shown_)
                    std::fputc('\n', stderr);
                stage_ = progress.stage;
            }
            if (progress.text != last_text_) {
                std::fprintf(stderr, "\r\033[K%s", progress.text.c_str());
                std::fflush(stderr);
                last_text_ = progress.text;
                shown_ = true;
            }
            return;
        }
        if (progress.stage != stage_) {
            std::fprintf(stderr, "%s\n", progress.text.c_str());
            std::fflush(stderr);
            stage_ = progress.stage;
        }
    }

    void finish()
    {
        if (enabled_ && tty_ && shown_) {
            std::fputc('\n', stderr);
            std::fflush(stderr);
        }
    }

  private:
    bool enabled_ = true;
    bool tty_ = false;
    bool shown_ = false;
    v2n::InstallStage stage_ = v2n::InstallStage::Downloading;
    std::string last_text_;
};

struct DownloadOptions {
    const char *out = ".";
    const char *work_dir = nullptr;
    const char *catalog = nullptr;
    const char *catalog_url = v2n::nps_games_tsv_url;
    int force = 0;
    int keep_pkg = 0;
    int skip_verify = 0;
    int refresh = 0;
    int offline = 0;
    int quiet = 0;
    int json = 0;
    int help = 0;
};

bool parse_args(int argc, char **argv, DownloadOptions &opts, std::string &title_id, int &exit_code)
{
    exit_code = 2;
    struct argparse_option options[] = {
        OPT_STRING(0, "out", &opts.out, "parent of <TITLE_ID>/ (default: .)", nullptr, 0, 0),
        OPT_STRING(0, "work-dir", &opts.work_dir, "staging location", nullptr, 0, 0),
        OPT_STRING(0, "catalog", &opts.catalog, "catalog cache file", nullptr, 0, 0),
        OPT_STRING(0, "catalog-url", &opts.catalog_url, "override the catalog URL", nullptr, 0, 0),
        OPT_BOOLEAN(0, "force", &opts.force, "replace an existing <out>/<TITLE_ID>", nullptr, 0,
                    OPT_NONEG),
        OPT_BOOLEAN(0, "keep-pkg", &opts.keep_pkg, "keep the downloaded .pkg", nullptr, 0,
                    OPT_NONEG),
        OPT_BOOLEAN(0, "skip-verify", &opts.skip_verify, "skip the SHA-256 check", nullptr, 0,
                    OPT_NONEG),
        OPT_BOOLEAN(0, "refresh", &opts.refresh, "re-download the catalog", nullptr, 0, OPT_NONEG),
        OPT_BOOLEAN(0, "offline", &opts.offline, "never fetch; require a cache", nullptr, 0,
                    OPT_NONEG),
        OPT_BOOLEAN('q', "quiet", &opts.quiet, "suppress progress messages", nullptr, 0,
                    OPT_NONEG),
        OPT_BOOLEAN(0, "json", &opts.json, "machine-readable result on stdout", nullptr, 0,
                    OPT_NONEG),
        OPT_BOOLEAN('h', "help", &opts.help, "show this text", nullptr, 0, OPT_NONEG),
        OPT_END(),
    };

    ArgumentCheck check;
    std::string error;
    if (!check_arguments(argc, argv, options, check, error)) {
        std::fprintf(stderr, "%s download: %s\n", program, error.c_str());
        std::fprintf(stderr, "Try '%s download --help'.\n", program);
        return false;
    }
    if (check.help) {
        print_download_usage();
        exit_code = 0;
        return false;
    }
    if (check.positional_count != 1) {
        if (check.positional_count == 0)
            std::fprintf(stderr, "%s download: a title ID is required\n\n", program);
        else
            std::fprintf(stderr, "%s download: unexpected argument\n\n", program);
        print_download_usage();
        return false;
    }

    struct argparse parser;
    argparse_init(&parser, options, nullptr, 0);
    argparse_parse(&parser, argc, const_cast<const char **>(argv));

    // argparse moves non-option arguments to the front; one was validated.
    title_id = argv[0];
    if (!valid_title_id(title_id)) {
        std::fprintf(stderr, "%s download: invalid title ID '%s'\n", program, title_id.c_str());
        return false;
    }
    if (opts.out[0] == '\0' || (opts.work_dir && opts.work_dir[0] == '\0') ||
        (opts.catalog && opts.catalog[0] == '\0') || opts.catalog_url[0] == '\0') {
        std::fprintf(stderr, "%s download: option values must not be empty\n", program);
        return false;
    }
    return true;
}
} // namespace

int utils::cmd_download(int argc, char **argv)
{
    DownloadOptions opts;
    std::string title_id;
    int exit_code = 2;
    if (!parse_args(argc, argv, opts, title_id, exit_code))
        return exit_code;

    std::signal(SIGINT, handle_signal);
    std::signal(SIGTERM, handle_signal);

    const bool quiet = opts.quiet != 0;

    v2n::CatalogFetchOptions fetch;
    fetch.url = opts.catalog_url;
    fetch.cache_path = opts.catalog ? opts.catalog : default_cache_path();
    fetch.force_refresh = opts.refresh != 0;
    fetch.offline = opts.offline != 0;

    v2n::CatalogFetchResult fetch_result;
    std::vector<v2n::NpsEntry> entries;
    if (!v2n::fetch_catalog(fetch, entries, fetch_result, &g_cancel)) {
        if (g_cancel.load()) {
            std::fprintf(stderr, "%s download: interrupted.\n", program);
            return 130;
        }
        std::fprintf(stderr, "%s download: %s\n", program,
                     fetch_result.error.empty() ? "could not load the catalog."
                                                : fetch_result.error.c_str());
        return 1;
    }
    if (!fetch_result.error.empty() && !quiet)
        std::fprintf(stderr, "%s download: warning: %s\n", program, fetch_result.error.c_str());

    const v2n::NpsEntry *entry = nullptr;
    for (const auto &candidate : entries) {
        if (candidate.title_id != title_id)
            continue;
        if (!entry) {
            entry = &candidate;
            continue;
        }
        if (candidate.pkg_url != entry->pkg_url || candidate.zrif != entry->zrif) {
            std::fprintf(stderr,
                         "%s download: %s appears more than once with different packages.\n",
                         program, title_id.c_str());
            return 3;
        }
    }
    if (!entry) {
        std::fprintf(stderr, "%s download: %s is not in the catalog.\n", program,
                     title_id.c_str());
        return 3;
    }

    std::error_code ec;
    const fs::path out_dir(opts.out);
    const fs::path dest = out_dir / title_id;
    if (opts.force == 0 && fs::is_directory(dest, ec)) {
        std::fprintf(stderr, "%s download: %s is already installed at %s (use --force)\n",
                     program, title_id.c_str(), dest.string().c_str());
        return 4;
    }

    fs::path work_dir;
    const bool auto_work = opts.work_dir == nullptr;
    if (auto_work) {
        fs::create_directories(out_dir, ec);
        if (ec) {
            std::fprintf(stderr, "%s download: could not create %s: %s\n", program,
                         out_dir.string().c_str(), ec.message().c_str());
            return 1;
        }
        std::string tmpl = (out_dir / ".v2n-work-XXXXXX").string();
        std::vector<char> buffer(tmpl.begin(), tmpl.end());
        buffer.push_back(0);
        char *created = mkdtemp(buffer.data());
        if (!created) {
            std::fprintf(stderr, "%s download: could not create a work directory in %s\n",
                         program, out_dir.string().c_str());
            return 1;
        }
        work_dir = created;
    } else {
        work_dir = opts.work_dir;
        fs::create_directories(work_dir, ec);
        if (ec) {
            std::fprintf(stderr, "%s download: could not create %s: %s\n", program,
                         work_dir.string().c_str(), ec.message().c_str());
            return 1;
        }
    }

    v2n::InstallRequest request;
    request.entry = *entry;
    request.out_dir = out_dir;
    request.work_dir = work_dir;
    request.verify_sha256 = opts.skip_verify == 0;
    request.keep_pkg = opts.keep_pkg != 0;
    request.replace_existing = opts.force != 0;

    ProgressLine line(quiet);
    const v2n::InstallOutcome outcome = v2n::download_and_install(
        request, [&](const v2n::InstallProgress &progress) { line.update(progress); }, &g_cancel);
    line.finish();

    if (outcome.result == v2n::InstallResult::Cancelled) {
        if (auto_work)
            fs::remove_all(work_dir, ec);
        std::fprintf(stderr, "%s download: %s\n", program,
                     outcome.error.empty() ? "cancelled." : outcome.error.c_str());
        return 130;
    }

    if (outcome.result != v2n::InstallResult::Ok) {
        const fs::path kept_stage = work_dir / "stage";
        if (auto_work && !fs::exists(kept_stage, ec))
            fs::remove_all(work_dir, ec);
        std::fprintf(stderr, "%s download: %s\n", program,
                     outcome.error.empty() ? "download failed." : outcome.error.c_str());
        if (auto_work && fs::exists(kept_stage, ec))
            std::fprintf(stderr, "%s download: stage kept at %s\n", program,
                         work_dir.string().c_str());
        return 1;
    }

    fs::path kept_pkg;
    if (opts.keep_pkg != 0) {
        const fs::path source = work_dir / "pkg" / (title_id + ".pkg");
        kept_pkg = out_dir / (title_id + ".pkg");
        fs::rename(source, kept_pkg, ec);
        if (ec) {
            ec.clear();
            fs::copy_file(source, kept_pkg, fs::copy_options::overwrite_existing, ec);
        }
        if (ec)
            kept_pkg.clear();
    }
    if (auto_work)
        fs::remove_all(work_dir, ec);

    if (opts.json != 0) {
        const char *sha = opts.skip_verify != 0 ? "skipped"
                          : (entry->sha256.empty() ? "unavailable" : "ok");
        std::printf("{\"titleId\":\"%s\",\"region\":\"%s\",\"path\":\"%s\",\"bytes\":%llu,"
                    "\"sha256\":\"%s\"}\n",
                    json_escape(entry->title_id).c_str(), json_escape(entry->region).c_str(),
                    json_escape(dest.string()).c_str(),
                    static_cast<unsigned long long>(entry->file_size), sha);
    } else {
        std::printf("Installed %s\n", dest.string().c_str());
        if (!kept_pkg.empty())
            std::fprintf(stderr, "Package kept at %s\n", kept_pkg.string().c_str());
    }
    return 0;
}
