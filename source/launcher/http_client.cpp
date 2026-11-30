#include "http_client.h"

#include <curl/curl.h>
#include <openssl/evp.h>

#include <cctype>
#include <cstdio>
#include <mutex>
#include <system_error>

namespace launcher
{
namespace fs = std::filesystem;

namespace
{
void ensure_curl_init()
{
    static std::once_flag once;
    std::call_once(once, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
}

struct TransferContext {
    std::string *mem = nullptr;
    std::FILE *file = nullptr;
    const std::atomic<bool> *cancel = nullptr;
    const HttpProgressFn *on_progress = nullptr;
    bool write_failed = false;
};

size_t write_cb(char *ptr, size_t size, size_t nmemb, void *userdata)
{
    auto *ctx = static_cast<TransferContext *>(userdata);
    const size_t total = size * nmemb;
    if (ctx->cancel && ctx->cancel->load())
        return 0;
    if (ctx->mem) {
        ctx->mem->append(ptr, total);
        return total;
    }
    if (ctx->file) {
        if (std::fwrite(ptr, 1, total, ctx->file) != total) {
            ctx->write_failed = true;
            return 0;
        }
        return total;
    }
    return 0;
}

int progress_cb(void *clientp, curl_off_t dltotal, curl_off_t dlnow, curl_off_t, curl_off_t)
{
    auto *ctx = static_cast<TransferContext *>(clientp);
    if (ctx->cancel && ctx->cancel->load())
        return 1;
    if (ctx->on_progress && *ctx->on_progress) {
        const uint64_t done = dlnow > 0 ? static_cast<uint64_t>(dlnow) : 0;
        const uint64_t total = dltotal > 0 ? static_cast<uint64_t>(dltotal) : 0;
        (*ctx->on_progress)(done, total);
    }
    return 0;
}

bool run_curl_get(const std::string &url, TransferContext &ctx, std::string &error_out)
{
    ensure_curl_init();
    CURL *curl = curl_easy_init();
    if (!curl) {
        error_out = "Could not initialize libcurl.";
        return false;
    }

    char errbuf[CURL_ERROR_SIZE]{};
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, errbuf);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(curl, CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "vita2native-launcher/1.0");
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 15L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1024L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 30L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &ctx);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, progress_cb);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &ctx);

    const CURLcode rc = curl_easy_perform(curl);
    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    curl_easy_cleanup(curl);

    if (rc == CURLE_OK)
        return true;

    if (ctx.cancel && ctx.cancel->load()) {
        error_out = "Download cancelled.";
    } else if (ctx.write_failed) {
        error_out = "Disk write failed.";
    } else if (rc == CURLE_HTTP_RETURNED_ERROR && status > 0) {
        error_out = "HTTP error " + std::to_string(status);
    } else if (errbuf[0] != '\0') {
        error_out = errbuf;
    } else {
        error_out = curl_easy_strerror(rc);
    }
    return false;
}
} // namespace

bool http_get_to_memory(const std::string &url, std::string &body_out, std::string &error_out,
                        const std::atomic<bool> *cancel, const HttpProgressFn &on_progress)
{
    body_out.clear();
    error_out.clear();
    TransferContext ctx;
    ctx.mem = &body_out;
    ctx.cancel = cancel;
    ctx.on_progress = on_progress ? &on_progress : nullptr;
    return run_curl_get(url, ctx, error_out);
}

bool http_get_to_file(const std::string &url, const fs::path &dest_path, std::string &error_out,
                      const std::atomic<bool> *cancel, const HttpProgressFn &on_progress)
{
    error_out.clear();
    std::error_code ec;
    if (dest_path.has_parent_path())
        fs::create_directories(dest_path.parent_path(), ec);

    std::FILE *fp = std::fopen(dest_path.c_str(), "wb");
    if (!fp) {
        error_out = "Could not open output file: " + dest_path.string();
        return false;
    }

    TransferContext ctx;
    ctx.file = fp;
    ctx.cancel = cancel;
    ctx.on_progress = on_progress ? &on_progress : nullptr;

    const bool ok = run_curl_get(url, ctx, error_out);
    std::fflush(fp);
    std::fclose(fp);
    if (!ok) {
        std::error_code rm_ec;
        fs::remove(dest_path, rm_ec);
    }
    return ok;
}

bool verify_file_sha256(const fs::path &path, const std::string &expected_hex, std::string &error_out)
{
    error_out.clear();
    if (expected_hex.size() != 64)
        return true;

    std::FILE *fp = std::fopen(path.c_str(), "rb");
    if (!fp) {
        error_out = "Could not open downloaded package for SHA-256 verification.";
        return false;
    }

    EVP_MD_CTX *ctx = EVP_MD_CTX_new();
    if (!ctx || EVP_DigestInit_ex(ctx, EVP_sha256(), nullptr) != 1) {
        if (ctx)
            EVP_MD_CTX_free(ctx);
        std::fclose(fp);
        error_out = "Could not initialize SHA-256 verifier.";
        return false;
    }

    char buf[65536];
    size_t n = 0;
    while ((n = std::fread(buf, 1, sizeof(buf), fp)) > 0)
        EVP_DigestUpdate(ctx, buf, n);
    const bool read_err = std::ferror(fp) != 0;
    std::fclose(fp);

    if (read_err) {
        EVP_MD_CTX_free(ctx);
        error_out = "Failed reading downloaded package.";
        return false;
    }

    unsigned char digest[EVP_MAX_MD_SIZE]{};
    unsigned int digest_len = 0;
    EVP_DigestFinal_ex(ctx, digest, &digest_len);
    EVP_MD_CTX_free(ctx);

    static constexpr char kHex[] = "0123456789abcdef";
    std::string actual;
    actual.reserve(digest_len * 2);
    for (unsigned int i = 0; i < digest_len; ++i) {
        actual.push_back(kHex[(digest[i] >> 4) & 0xf]);
        actual.push_back(kHex[digest[i] & 0xf]);
    }

    for (size_t i = 0; i < expected_hex.size(); ++i) {
        const char e = static_cast<char>(std::tolower(static_cast<unsigned char>(expected_hex[i])));
        if (e != actual[i]) {
            error_out = "SHA-256 checksum mismatch.";
            return false;
        }
    }
    return true;
}
} // namespace launcher
