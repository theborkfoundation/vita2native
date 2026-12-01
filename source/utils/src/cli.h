#pragma once

namespace utils
{
inline constexpr const char *program = "v2n-utils";

void print_usage();
void print_extract_usage();
void print_download_usage();
void print_search_usage();

int cmd_extract(int argc, char **argv);
int cmd_download(int argc, char **argv);
int cmd_search(int argc, char **argv);
} // namespace utils
