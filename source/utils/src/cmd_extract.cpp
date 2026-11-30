#include "cli.h"

#include <cstdio>

#include "args.h"
#include "argparse.h"
#include "extract.h"
#include "pkg_reader.h"

namespace
{
const char *content_type_name(uint32_t type)
{
    switch (type) {
    case 0x15:
        return "app";
    case 0x16:
        return "dlc";
    case 0x1A:
        return "patch";
    case 0x1F:
        return "theme";
    default:
        return "unknown";
    }
}

void list_package(const v2n_pkg *pkg)
{
    std::printf("content id: %s\n", v2n_pkg_content_id(pkg));
    std::printf("title id:   %s\n", v2n_pkg_title_id(pkg));
    std::printf("title:      %s\n", v2n_pkg_title(pkg));
    std::printf("type:       0x%02x (%s)\n", v2n_pkg_content_type(pkg),
                content_type_name(v2n_pkg_content_type(pkg)));
    std::printf("entries:    %zu\n\n", v2n_pkg_entry_count(pkg));

    for (size_t i = 0; i < v2n_pkg_entry_count(pkg); i++) {
        const v2n_pkg_entry *entry = v2n_pkg_entry_at(pkg, i);
        std::printf("  %-64s %10llu %s\n", entry->name, (unsigned long long)entry->size,
                    entry->is_dir ? "dir" : "");
    }
}

void progress_cb(void *context, const char *message)
{
    const bool quiet = *static_cast<const bool *>(context);
    if (!quiet && message && message[0])
        std::fprintf(stderr, "%s\n", message);
}
} // namespace

int utils::cmd_extract(int argc, char **argv)
{
    struct {
        const char *pkg = nullptr;
        const char *out = ".";
        const char *work_bin = nullptr;
        const char *zrif = nullptr;
        int list = 0;
        int keep_temp = 0;
        int skip_self = 0;
        int quiet = 0;
        int help = 0;
    } opts;

    struct argparse_option options[] = {
        OPT_STRING(0, "pkg", &opts.pkg, "package to read", nullptr, 0, 0),
        OPT_STRING(0, "out", &opts.out, "output directory (default: .)", nullptr, 0, 0),
        OPT_STRING(0, "work-bin", &opts.work_bin, "NoNpDrm work.bin license", nullptr, 0, 0),
        OPT_STRING(0, "zrif", &opts.zrif, "license as a zRIF string", nullptr, 0, 0),
        OPT_BOOLEAN(0, "list", &opts.list, "print the contents and exit", nullptr, 0, OPT_NONEG),
        OPT_BOOLEAN(0, "keep-temp", &opts.keep_temp, "keep the intermediate pkg extraction",
                    nullptr, 0, OPT_NONEG),
        OPT_BOOLEAN(0, "no-self", &opts.skip_self, "stop before SELF decryption", nullptr, 0,
                    OPT_NONEG),
        OPT_BOOLEAN('q', "quiet", &opts.quiet, "suppress progress messages", nullptr, 0,
                    OPT_NONEG),
        OPT_BOOLEAN('h', "help", &opts.help, "show this text", nullptr, 0, OPT_NONEG),
        OPT_END(),
    };

    ArgumentCheck check;
    std::string error;
    if (!check_arguments(argc, argv, options, check, error)) {
        std::fprintf(stderr, "%s extract: %s\n", program, error.c_str());
        std::fprintf(stderr, "Try '%s extract --help'.\n", program);
        return 2;
    }
    if (check.help) {
        print_extract_usage();
        return 0;
    }
    if (check.positional_count > 0) {
        std::fprintf(stderr, "%s extract: unexpected argument\n", program);
        return 2;
    }

    struct argparse parser;
    argparse_init(&parser, options, nullptr, 0);
    argparse_parse(&parser, argc, const_cast<const char **>(argv));

    if (!opts.pkg || opts.pkg[0] == '\0') {
        print_extract_usage();
        return 2;
    }

    if (opts.list) {
        char pkg_error[512] = { 0 };
        v2n_pkg *pkg = v2n_pkg_open(opts.pkg, pkg_error, sizeof(pkg_error));
        if (!pkg) {
            std::fprintf(stderr, "%s extract: %s: %s\n", program, opts.pkg, pkg_error);
            return 1;
        }
        list_package(pkg);
        v2n_pkg_close(pkg);
        return 0;
    }

    bool quiet = opts.quiet != 0;
    V2nExtractOptions options_extract;
    options_extract.pkg_path = opts.pkg;
    options_extract.out_dir = opts.out;
    options_extract.work_bin = opts.work_bin;
    options_extract.zrif = opts.zrif;
    options_extract.keep_temp = opts.keep_temp != 0;
    options_extract.skip_self = opts.skip_self != 0;
    options_extract.progress_context = &quiet;
    options_extract.progress = progress_cb;
    return v2n_extract_package(options_extract);
}
