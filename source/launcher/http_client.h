#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

namespace launcher
{
using HttpProgressFn = std::function<void(uint64_t downloaded, uint64_t total)>;

bool http_get_to_memory(const std::string &url, std::string &body_out, std::string &error_out,
                        const std::atomic<bool> *cancel = nullptr,
                        const HttpProgressFn &on_progress = {});

bool http_get_to_file(const std::string &url, const std::filesystem::path &dest_path,
                      std::string &error_out, const std::atomic<bool> *cancel = nullptr,
                      const HttpProgressFn &on_progress = {});

bool verify_file_sha256(const std::filesystem::path &path, const std::string &expected_hex,
                        std::string &error_out);
} // namespace launcher
