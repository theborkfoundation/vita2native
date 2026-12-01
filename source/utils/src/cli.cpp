#include "cli.h"

#include <cstdio>

namespace utils
{
void print_usage()
{
    std::printf("%s - Vita2Native host utilities\n\n"
                "usage:\n"
                "  %s extract --pkg <file.pkg> [options]\n"
                "  %s download <TITLE_ID> [options]\n"
                "  %s search [<term>...] [options]\n"
                "  %s --help | --version\n\n"
                "Run \"%s <command> --help\" for command options.\n",
                program, program, program, program, program, program);
}

void print_extract_usage()
{
    std::printf("usage: %s extract --pkg <file.pkg> [options]\n\n"
                "Decrypt a Vita .pkg into a runnable game directory.\n\n"
                "  --pkg <file>        package to read\n"
                "  --out <dir>         output directory (default: .)\n"
                "  --work-bin <file>   NoNpDrm work.bin license (replaces --zrif)\n"
                "  --zrif <string>     license as a zRIF string (replaces --work-bin)\n"
                "  --list              print the contents and exit (no license needed)\n"
                "  --keep-temp         keep the intermediate pkg extraction\n"
                "  --no-self           stop before SELF decryption\n"
                "  -q, --quiet         suppress progress messages\n"
                "  -h, --help          this text\n\n"
                "Without a license the pkg layer is still decrypted, but the game\n"
                "files stay PFS-encrypted; the tool then stops with an error.\n",
                program);
}

void print_download_usage()
{
    std::printf("usage: %s download <TITLE_ID> [options]\n\n"
                "Download a title from the NoPayStation catalog and install it as\n"
                "<out>/<TITLE_ID>/, the same layout `extract` produces.\n\n"
                "  --out <dir>         parent of <TITLE_ID>/ (default: .)\n"
                "  --force             replace an existing <out>/<TITLE_ID>\n"
                "  --keep-pkg          keep the downloaded .pkg next to the output\n"
                "  --work-dir <dir>    staging location (default: <out>/.v2n-work-XXXXXX)\n"
                "  --skip-verify       skip the SHA-256 check\n"
                "  --catalog <file>    catalog cache (default: $XDG_CACHE_HOME/%s/PSV_GAMES.tsv)\n"
                "  --catalog-url <url> override the catalog URL\n"
                "  --refresh           re-download the catalog instead of using the cache\n"
                "  --offline           never fetch; fail if no cache exists\n"
                "  -q, --quiet         suppress progress messages\n"
                "  --json              machine-readable result on stdout\n"
                "  -h, --help          this text\n\n"
                "Exit codes: 0 ok, 1 failure, 2 usage, 3 title not in catalog,\n"
                "4 already installed, 130 interrupted.\n",
                program, program);
}

void print_search_usage()
{
    std::printf("usage: %s search [<term>...] [options]\n\n"
                "Search the NoPayStation catalog and print the matches. Never\n"
                "downloads.\n\n"
                "  --region <REGION>   only titles from this region (US, EU, JP, ASIA, ALL;\n"
                "                      default ALL)\n"
                "  --title-id <ID>     only this exact title ID\n"
                "  --out <dir>         mark titles already installed under <dir>\n"
                "  --sort <key>        name (default), size, or id\n"
                "  --limit <n>         show at most n matches (default 50; 0 = no limit)\n"
                "  --catalog <file>    catalog cache (default: $XDG_CACHE_HOME/%s/PSV_GAMES.tsv)\n"
                "  --catalog-url <url> override the catalog URL\n"
                "  --refresh           re-download the catalog instead of using the cache\n"
                "  --offline           never fetch; fail if no cache exists\n"
                "  --json              machine-readable results on stdout\n"
                "  -q, --quiet         suppress the summary and warnings\n"
                "  -h, --help          this text\n\n"
                "Terms are matched case-insensitively against the title name and the\n"
                "title ID, and every term must match. With no terms, every entry the\n"
                "filters allow is listed. `--json` plus\n"
                "jq -r '.results[].titleId' prints bare title IDs.\n\n"
                "Exit codes: 0 matches found, 1 failure, 2 usage, 5 no matches,\n"
                "130 interrupted.\n",
                program, program);
}
} // namespace utils
