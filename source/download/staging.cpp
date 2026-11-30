#include "staging.h"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <system_error>
#include <vector>

#ifdef __linux__
#include <fcntl.h>
#include <sys/syscall.h>
#include <unistd.h>
#ifndef RENAME_NOREPLACE
#define RENAME_NOREPLACE (1 << 0)
#endif
#elif defined(__APPLE__)
#include <sys/stdio.h>
#endif

namespace v2n
{
int move_title_no_replace(const fs::path &from, const fs::path &to)
{
#ifdef __linux__
    return static_cast<int>(syscall(SYS_renameat2, AT_FDCWD, from.c_str(), AT_FDCWD,
                                    to.c_str(), RENAME_NOREPLACE));
#elif defined(__APPLE__)
    return renamex_np(from.c_str(), to.c_str(), RENAME_EXCL);
#else
    (void)from;
    (void)to;
    errno = ENOTSUP;
    return -1;
#endif
}

bool finalize_staged_title(const fs::path &stage_dir, const fs::path &games_path,
                           std::string &title_id_out, std::string &short_status_out,
                           std::string &error_msg_out)
{
    std::error_code ec;
    std::vector<fs::path> outputs;
    fs::directory_iterator it(stage_dir, ec), end;
    while (!ec && it != end) {
        if (it->is_directory(ec) && it->path().filename().string().rfind(".v2n-temp-", 0) != 0)
            outputs.push_back(it->path());
        it.increment(ec);
    }
    if (ec || outputs.size() != 1) {
        short_status_out = "Output invalid";
        error_msg_out = "Import output invalid. See staging folder.";
        return false;
    }

    title_id_out = outputs[0].filename().string();
    const fs::path dest = games_path / title_id_out;
    if (move_title_no_replace(outputs[0], dest) != 0) {
        if (errno == EEXIST || errno == ENOTEMPTY) {
            fs::remove_all(stage_dir, ec);
            short_status_out = "Already exists";
            error_msg_out = "Title already exists: " + title_id_out;
            return false;
        }
        if (errno == EXDEV) {
            // --work-dir on another filesystem: copy instead of rename.
            if (fs::exists(dest, ec)) {
                fs::remove_all(stage_dir, ec);
                short_status_out = "Already exists";
                error_msg_out = "Title already exists: " + title_id_out;
                return false;
            }
            std::error_code copy_ec;
            fs::copy(outputs[0], dest, fs::copy_options::recursive, copy_ec);
            if (!copy_ec) {
                fs::remove_all(outputs[0], ec);
                fs::remove_all(stage_dir, ec);
                return true;
            }
            std::error_code rm_ec;
            fs::remove_all(dest, rm_ec);
            short_status_out = "Move failed";
            error_msg_out = "Could not move title. Saved in " + stage_dir.string();
            return false;
        }
        fprintf(stderr, "Could not move title from %s to %s: %s\n", stage_dir.string().c_str(),
                dest.string().c_str(), std::strerror(errno));
        short_status_out = "Move failed";
        error_msg_out = "Could not move title. Saved in " + stage_dir.string();
        return false;
    }
    fs::remove_all(stage_dir, ec);
    return true;
}
} // namespace v2n
