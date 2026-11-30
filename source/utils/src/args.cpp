#include "args.h"

#include <cstddef>
#include <cstring>

namespace utils
{
namespace
{
bool is_boolean(const struct argparse_option *option)
{
    return option->type == ARGPARSE_OPT_BOOLEAN || option->type == ARGPARSE_OPT_BIT;
}

// Matches `--long`, `--long=value` and `-s`. On success, `consumed` is the
// number of characters the option itself took.
bool option_matches(const struct argparse_option *option, const char *arg, size_t &consumed)
{
    if (arg[0] == '-' && arg[1] == '-') {
        const char *name = arg + 2;
        if (!option->long_name)
            return false;
        const size_t length = std::strlen(option->long_name);
        if (std::strncmp(name, option->long_name, length) != 0)
            return false;
        if (name[length] == '\0' || name[length] == '=') {
            consumed = 2 + length;
            return true;
        }
        return false;
    }
    if (option->short_name == 0 || option->short_name != arg[1])
        return false;
    consumed = 2;
    return true;
}
} // namespace

bool check_arguments(int argc, char **argv, const struct argparse_option *options,
                     ArgumentCheck &check, std::string &error)
{
    check = ArgumentCheck{};
    bool after_separator = false;

    for (int i = 1; i < argc; ++i) {
        const char *arg = argv[i];
        if (!after_separator && std::strcmp(arg, "--") == 0) {
            after_separator = true;
            continue;
        }
        if (after_separator) {
            ++check.positional_count;
            continue;
        }
        if (arg[0] == '\0') {
            error = "empty argument";
            return false;
        }
        if (arg[0] != '-' || arg[1] == '\0') {
            ++check.positional_count;
            continue;
        }

        const struct argparse_option *match = nullptr;
        size_t consumed = 0;
        for (const struct argparse_option *option = options; option->type != ARGPARSE_OPT_END;
             ++option) {
            if (option_matches(option, arg, consumed)) {
                match = option;
                break;
            }
        }
        if (!match) {
            error = std::string("unknown option: ") + arg;
            return false;
        }

        const bool takes_value = !is_boolean(match);
        const bool long_option = arg[1] == '-';
        const bool has_inline = long_option ? (arg[consumed] == '=') : (arg[2] != '\0');
        if (!takes_value && has_inline) {
            // argparse would parse "-qX" as more short options and "--flag=" as
            // an assignment; reject both here so the pre-check and parser agree.
            error = std::string("option takes no value: ") + arg;
            return false;
        }
        if (match->long_name && std::strcmp(match->long_name, "help") == 0) {
            check.help = true;
            return true;
        }
        if (takes_value && !has_inline) {
            if (i + 1 >= argc) {
                error = std::string("option needs a value: ") + arg;
                return false;
            }
            ++i;
        }
    }
    return true;
}
} // namespace utils
