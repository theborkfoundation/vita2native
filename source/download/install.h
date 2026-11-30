#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

#include "nopaystation.h"

namespace v2n
{
enum class InstallStage { Downloading, Verifying, Extracting, Finalizing };

struct InstallProgress {
    InstallStage stage = InstallStage::Downloading;
    std::string text;
    float fraction = -1.0f; // overall 0..1, negative when unknown
};

struct InstallRequest {
    NpsEntry entry;
    std::filesystem::path out_dir;  // <out_dir>/<TITLE_ID> is created
    std::filesystem::path work_dir; // existing directory for scratch files
    bool verify_sha256 = true;
    bool keep_pkg = false;
    bool replace_existing = false;
};

enum class InstallResult { Ok, AlreadyExists, Cancelled, Failed };

struct InstallOutcome {
    InstallResult result = InstallResult::Failed;
    std::string error;
    // True when the staging directory (and import.log) was kept for diagnosis.
    bool artifacts_left = false;
};

using InstallProgressFn = std::function<void(const InstallProgress &)>;

// Synchronous download -> verify -> extract -> install. The caller owns
// work_dir and removes it; this function only manages its pkg/ and stage/
// subdirectories.
InstallOutcome download_and_install(const InstallRequest &request,
                                    const InstallProgressFn &progress,
                                    const std::atomic<bool> *cancel);
} // namespace v2n
