#include "download_service.h"

#include "install.h"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <mutex>
#include <system_error>
#include <thread>
#include <utility>

#include <unistd.h>

namespace launcher::next
{
namespace fs = std::filesystem;

namespace
{
template <typename Event> class BoundedQueue
{
  public:
    bool send(Event event)
    {
        std::unique_lock<std::mutex> lock(mutex_);
        space_.wait(lock, [&] { return closed_ || queue_.size() < capacity; });
        if (closed_)
            return false;
        queue_.push_back(std::move(event));
        return true;
    }

    bool try_receive(Event &event)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (queue_.empty())
            return false;
        event = std::move(queue_.front());
        queue_.pop_front();
        space_.notify_one();
        return true;
    }

    void close()
    {
        std::lock_guard<std::mutex> lock(mutex_);
        closed_ = true;
        space_.notify_all();
    }

  private:
    static constexpr size_t capacity = 16;
    std::mutex mutex_;
    std::condition_variable space_;
    std::deque<Event> queue_;
    bool closed_ = false;
};

fs::path make_work_dir(const fs::path &games_path, std::string &error_out)
{
    std::error_code ec;
    fs::create_directories(games_path, ec);
    if (ec) {
        error_out = "Could not create games directory: " + ec.message();
        return {};
    }

    std::string tmpl = (games_path / ".v2n-work-XXXXXX").string();
    std::vector<char> buffer(tmpl.begin(), tmpl.end());
    buffer.push_back('\0');
    char *path = mkdtemp(buffer.data());
    if (!path) {
        error_out = "Could not create staging directory.";
        return {};
    }
    return fs::path(path);
}
} // namespace

struct DownloadService::Impl {
    fs::path games_path;
    fs::path cache_path;

    std::atomic<bool> catalog_cancel{ false };
    std::atomic<bool> install_cancel{ false };
    std::atomic<bool> extracting{ false };
    bool catalog_running = false;
    bool install_running = false;
    BoundedQueue<CatalogUpdate> catalog_queue;
    BoundedQueue<InstallUpdate> install_queue;
    std::thread catalog_thread;
    std::thread install_thread;

    Impl(fs::path games, fs::path cache) : games_path(std::move(games)), cache_path(std::move(cache))
    {
    }

    ~Impl()
    {
        catalog_cancel.store(true);
        install_cancel.store(true);
        catalog_queue.close();
        install_queue.close();
        if (catalog_thread.joinable())
            catalog_thread.join();
        if (install_thread.joinable())
            install_thread.join();
    }
};

DownloadService::DownloadService(fs::path games_path, fs::path cache_path)
    : impl_(std::make_unique<Impl>(std::move(games_path), std::move(cache_path)))
{
}

DownloadService::~DownloadService() = default;

bool DownloadService::catalog_busy() const
{
    return impl_->catalog_running;
}

void DownloadService::start_catalog(bool force_refresh)
{
    Impl &impl = *impl_;
    if (impl.catalog_running)
        return;
    if (impl.catalog_thread.joinable())
        impl.catalog_thread.join();

    impl.catalog_running = true;
    impl.catalog_cancel.store(false);

    v2n::CatalogFetchOptions options;
    options.cache_path = impl.cache_path;
    options.force_refresh = force_refresh;

    try {
        impl.catalog_thread = std::thread([&impl, options] {
            CatalogUpdate update;
            v2n::CatalogFetchResult result;
            update.ok = v2n::fetch_catalog(options, update.entries, result, &impl.catalog_cancel);
            update.error = result.error;
            impl.catalog_queue.send(std::move(update));
        });
    } catch (const std::exception &error) {
        impl.catalog_running = false;
        CatalogUpdate update;
        update.ok = false;
        update.error = std::string("Could not start catalog worker: ") + error.what();
        impl.catalog_queue.send(std::move(update));
    }
}

bool DownloadService::poll_catalog(CatalogUpdate &update)
{
    Impl &impl = *impl_;
    if (!impl.catalog_queue.try_receive(update))
        return false;
    impl.catalog_running = false;
    if (impl.catalog_thread.joinable())
        impl.catalog_thread.join();
    return true;
}

bool DownloadService::install_busy() const
{
    return impl_->install_running;
}

bool DownloadService::install_extracting() const
{
    return impl_->extracting.load();
}

void DownloadService::cancel_install()
{
    impl_->install_cancel.store(true);
}

bool DownloadService::start_install(const v2n::NpsEntry &entry, std::string &error_out)
{
    Impl &impl = *impl_;
    if (impl.install_running) {
        error_out = "A download is already running.";
        return false;
    }
    if (impl.install_thread.joinable())
        impl.install_thread.join();

    const fs::path work_dir = make_work_dir(impl.games_path, error_out);
    if (work_dir.empty())
        return false;

    impl.install_running = true;
    impl.install_cancel.store(false);
    impl.extracting.store(false);

    const fs::path games_path = impl.games_path;
    try {
        impl.install_thread = std::thread([&impl, entry, games_path, work_dir] {
            v2n::InstallRequest request;
            request.entry = entry;
            request.out_dir = games_path;
            request.work_dir = work_dir;

            const v2n::InstallOutcome outcome = v2n::download_and_install(
                request,
                [&impl](const v2n::InstallProgress &progress) {
                    if (progress.stage == v2n::InstallStage::Extracting ||
                        progress.stage == v2n::InstallStage::Finalizing)
                        impl.extracting.store(true);
                    InstallUpdate update;
                    update.text = progress.text;
                    update.fraction = progress.fraction;
                    impl.install_queue.send(std::move(update));
                },
                &impl.install_cancel);

            impl.extracting.store(false);
            InstallUpdate final;
            final.finished = true;
            final.ok = outcome.result == v2n::InstallResult::Ok;
            final.cancelled = outcome.result == v2n::InstallResult::Cancelled;
            final.error = outcome.error;
            final.text = final.ok ? "Installed"
                                  : (outcome.error.empty() ? "Download failed." : outcome.error);
            if (final.ok || !outcome.artifacts_left) {
                std::error_code ec;
                fs::remove_all(work_dir, ec);
            }
            impl.install_queue.send(std::move(final));
        });
    } catch (const std::exception &error) {
        impl.install_running = false;
        impl.extracting.store(false);
        std::error_code ec;
        fs::remove_all(work_dir, ec);
        error_out = std::string("Could not start install worker: ") + error.what();
        return false;
    }
    return true;
}

bool DownloadService::poll_install(InstallUpdate &update)
{
    Impl &impl = *impl_;
    if (!impl.install_queue.try_receive(update))
        return false;
    if (update.finished) {
        impl.install_running = false;
        if (impl.install_thread.joinable())
            impl.install_thread.join();
    }
    return true;
}
} // namespace launcher::next
