#include "install.h"

#include "extract.h"
#include "http_client.h"
#include "staging.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <exception>
#include <system_error>
#include <utility>

namespace v2n
{
namespace fs = std::filesystem;

namespace
{
void remove_all_silent(const fs::path &path)
{
    std::error_code ec;
    fs::remove_all(path, ec);
}

void report(const InstallProgressFn &progress, InstallStage stage, std::string text,
            float fraction)
{
    if (progress)
        progress(InstallProgress{ stage, std::move(text), fraction });
}

struct ExtractProgressContext {
    const InstallProgressFn *progress = nullptr;
};

void extract_progress_cb(void *context, const char *message)
{
    auto *ctx = static_cast<ExtractProgressContext *>(context);
    if (!ctx->progress || !*ctx->progress)
        return;
    float fraction = 0.85f;
    if (std::strstr(message, "game files"))
        fraction = 0.90f;
    else if (std::strstr(message, "executables"))
        fraction = 0.96f;
    report(*ctx->progress, InstallStage::Extracting, message, fraction);
}
} // namespace

InstallOutcome download_and_install(const InstallRequest &request,
                                    const InstallProgressFn &progress,
                                    const std::atomic<bool> *cancel)
{
    InstallOutcome outcome;
    const NpsEntry &entry = request.entry;

    std::error_code ec;
    fs::create_directories(request.out_dir, ec);
    if (ec) {
        outcome.error = "Could not create output directory: " + ec.message();
        return outcome;
    }
    fs::create_directories(request.work_dir, ec);
    if (ec) {
        outcome.error = "Could not create work directory: " + ec.message();
        return outcome;
    }

    const fs::path dest = request.out_dir / entry.title_id;
    if (!request.replace_existing && fs::is_directory(dest, ec)) {
        outcome.result = InstallResult::AlreadyExists;
        outcome.error = "Title already exists: " + entry.title_id;
        return outcome;
    }

    const fs::path pkg_dir = request.work_dir / "pkg";
    const fs::path stage_dir = request.work_dir / "stage";
    const fs::path pkg_path = pkg_dir / (entry.title_id + ".pkg");
    fs::create_directories(pkg_dir, ec);
    if (!ec)
        fs::create_directories(stage_dir, ec);
    if (ec) {
        remove_all_silent(pkg_dir);
        remove_all_silent(stage_dir);
        outcome.error = "Could not create staging directories: " + ec.message();
        return outcome;
    }

    report(progress, InstallStage::Downloading, "Connecting...", 0.0f);

    auto last_emit = std::chrono::steady_clock::now() - std::chrono::seconds(1);
    int last_pct = -1;
    std::string err;
    const bool fetched = http_get_to_file(
        entry.pkg_url, pkg_path, err, cancel, [&](uint64_t done, uint64_t total) {
            const uint64_t eff_total = total > 0 ? total : entry.file_size;
            const int pct =
                eff_total > 0
                    ? static_cast<int>(std::min<uint64_t>(100, (done * 100) / eff_total))
                    : -1;
            const auto now = std::chrono::steady_clock::now();
            const bool due = (now - last_emit >= std::chrono::milliseconds(150)) ||
                             (pct >= 0 && pct != last_pct) ||
                             (eff_total > 0 && done >= eff_total);
            if (!due)
                return;
            last_emit = now;
            last_pct = pct;

            std::string text = "Downloading " + format_byte_size(done);
            float bar = -1.0f;
            if (eff_total > 0) {
                text += " / " + format_byte_size(eff_total) + " (" + std::to_string(pct) + "%)";
                bar = 0.80f * static_cast<float>(done) / static_cast<float>(eff_total);
            }
            report(progress, InstallStage::Downloading, std::move(text), bar);
        });

    if (!fetched) {
        const bool cancelled = cancel && cancel->load();
        remove_all_silent(pkg_dir);
        remove_all_silent(stage_dir);
        outcome.result = cancelled ? InstallResult::Cancelled : InstallResult::Failed;
        outcome.error = err.empty() ? "Download failed." : err;
        return outcome;
    }

    if (cancel && cancel->load()) {
        remove_all_silent(pkg_dir);
        remove_all_silent(stage_dir);
        outcome.result = InstallResult::Cancelled;
        outcome.error = "Download cancelled.";
        return outcome;
    }

    if (request.verify_sha256 && !entry.sha256.empty()) {
        report(progress, InstallStage::Verifying, "Verifying package SHA-256...", 0.82f);
        if (!verify_file_sha256(pkg_path, entry.sha256, err)) {
            remove_all_silent(pkg_dir);
            remove_all_silent(stage_dir);
            outcome.error = err;
            return outcome;
        }
        if (cancel && cancel->load()) {
            remove_all_silent(pkg_dir);
            remove_all_silent(stage_dir);
            outcome.result = InstallResult::Cancelled;
            outcome.error = "Download cancelled.";
            return outcome;
        }
    }

    report(progress, InstallStage::Extracting, "Extracting package...", 0.85f);

    int result = -1;
    const fs::path log_path = stage_dir / "import.log";
    std::FILE *log = std::fopen(log_path.string().c_str(), "w");
    if (log) {
        result = 1;
        try {
            V2nExtractOptions options;
            const std::string pkg_str = pkg_path.string();
            const std::string stage_str = stage_dir.string();
            options.pkg_path = pkg_str.c_str();
            options.zrif = entry.zrif.c_str();
            options.out_dir = stage_str.c_str();
            options.log = log;
            ExtractProgressContext progress_context{ &progress };
            options.progress_context = &progress_context;
            options.progress = extract_progress_cb;
            result = v2n_extract_package(options);
        } catch (const std::exception &e) {
            std::fprintf(log, "Download install failed: %s\n", e.what());
        } catch (...) {
            std::fprintf(log, "Download install failed: unexpected exception\n");
        }
        std::fclose(log);
    }

    if (!request.keep_pkg)
        remove_all_silent(pkg_dir);

    if (result != 0) {
        outcome.result = InstallResult::Failed;
        outcome.error = result < 0 ? "Could not create import log."
                                   : "Install failed. Log: " + log_path.string();
        outcome.artifacts_left = result > 0;
        return outcome;
    }

    report(progress, InstallStage::Finalizing, "Installing...", 0.99f);

    fs::path replaced;
    if (request.replace_existing && fs::is_directory(dest, ec)) {
        replaced = request.work_dir / "replaced";
        remove_all_silent(replaced);
        fs::rename(dest, replaced, ec);
        if (ec) {
            outcome.error = "Could not replace existing title: " + ec.message();
            return outcome;
        }
    }

    std::string title_id;
    std::string short_status;
    std::string error_msg;
    if (!finalize_staged_title(stage_dir, request.out_dir, title_id, short_status, error_msg)) {
        if (!replaced.empty()) {
            std::error_code restore_ec;
            fs::rename(replaced, dest, restore_ec);
        }
        outcome.error = error_msg;
        outcome.artifacts_left = fs::exists(stage_dir, ec);
        return outcome;
    }
    if (!replaced.empty())
        remove_all_silent(replaced);

    report(progress, InstallStage::Finalizing, "Installed", 1.0f);
    outcome.result = InstallResult::Ok;
    return outcome;
}
} // namespace v2n
