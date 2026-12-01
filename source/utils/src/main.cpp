#include "cli.h"

#include <cstdio>
#include <cstring>

namespace
{
void usage()
{
    utils::print_usage();
}
} // namespace

int main(int argc, char **argv)
{
    const char *command = argc > 1 ? argv[1] : nullptr;
    if (!command || std::strcmp(command, "-h") == 0 || std::strcmp(command, "--help") == 0) {
        usage();
        return command ? 0 : 2;
    }
    if (std::strcmp(command, "--version") == 0) {
        std::printf("%s %s\n", utils::program, V2N_UTILS_VERSION);
        return 0;
    }
    if (std::strcmp(command, "extract") == 0)
        return utils::cmd_extract(argc - 1, argv + 1);
    if (std::strcmp(command, "download") == 0)
        return utils::cmd_download(argc - 1, argv + 1);
    if (std::strcmp(command, "search") == 0)
        return utils::cmd_search(argc - 1, argv + 1);

    std::fprintf(stderr, "%s: unknown command '%s'\n\n", utils::program, command);
    usage();
    return 2;
}
