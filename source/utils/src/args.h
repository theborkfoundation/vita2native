#pragma once

#include <string>

#include "argparse.h"

namespace utils
{
struct ArgumentCheck {
    bool help = false;
    int positional_count = 0;
};

// argparse exits the process on an unknown option or a missing value, and
// prints its usage on stdout. Pre-check argv against the same option table so
// usage errors stay under our control: exit code 2, message on stderr.
// `--help` wins over anything after it, like the emulator's CLI.
bool check_arguments(int argc, char **argv, const struct argparse_option *options,
                     ArgumentCheck &check, std::string &error);
} // namespace utils
