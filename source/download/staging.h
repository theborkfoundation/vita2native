#pragma once

#include <filesystem>
#include <string>

namespace v2n
{
namespace fs = std::filesystem;

// Staging and the destination share a directory/filesystem. Never replace an
// existing title, even if it appears after the import begins.
int move_title_no_replace(const fs::path &from, const fs::path &to);

// Shared directory scan + non-replacing move, used by local/Web imports, the
// download pipeline and v2n-utils. Cleans up stage_dir on success or duplicate.
bool finalize_staged_title(const fs::path &stage_dir, const fs::path &games_path,
                           std::string &title_id_out, std::string &short_status_out,
                           std::string &error_msg_out);
} // namespace v2n
