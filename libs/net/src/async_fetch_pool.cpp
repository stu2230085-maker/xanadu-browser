#include <xanadu/net/async_fetch_pool.hpp>

#include <algorithm>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

namespace xanadu::net {

struct AsyncFetchPool::Impl {
    FetchOptions default_opts;
    std::mutex privacy_mutex;
    std::shared_ptr<privacy::PrivacyManager> privacy_mgr;
    std::shared_ptr<TofuCertStore> tofu_store;

    std::mutex queue_mutex;
    std::condition_variable queue_cv;
    std::deque<FetchRequest> pending;
    bool shutting_down{false};

    std::mutex completed_mutex;
    std::condition_variable completed_cv;
    std::vector<FetchCompletion> completed;

    std::vector<std::jthread> workers;

    Impl(
        std::size_t worker_count,
        FetchOptions opts,
        std::shared_ptr<privacy::PrivacyManager> pm,
        std::shared_ptr<TofuCertStore> tofu)
        : default_opts(std::move(opts)), privacy_mgr(std::move(pm)), tofu_store(std::move(tofu)) {
        const std::size_t count = std::max<std::size_t>(1, worker_count);
        workers.reserve(count);
        for (std::size_t i = 0; i < count; ++i) {
            workers.emplace_back([this](std::stop_token worker_stop) {
                worker_loop(worker_stop);
            });
        }
    }

    ~Impl() {
        {
            std::lock_guard<std::mutex> lock(queue_mutex);
            shutting_down = true;
        }
        queue_cv.notify_all();
        for (auto& w : workers) {
            w.request_stop();
        }
        workers.clear();
        completed_cv.notify_all();
    }

    void worker_loop(std::stop_token worker_stop) {
        // Each worker thread owns its own dedicated Fetcher / CURL* handle (zero lock contention).
        Fetcher local_fetcher(default_opts);

        while (!worker_stop.stop_requested()) {
            FetchRequest req;
            {
                std::unique_lock<std::mutex> lock(queue_mutex);
                queue_cv.wait(lock, [this, &worker_stop]() {
                    return shutting_down || worker_stop.stop_requested() || !pending.empty();
                });
                if ((shutting_down || worker_stop.stop_requested()) && pending.empty()) {
                    return;
                }
                if (pending.empty()) {
                    continue;
                }
                req = std::move(pending.front());
                pending.pop_front();
            }

            {
                std::lock_guard<std::mutex> lock(privacy_mutex);
                local_fetcher.set_privacy_manager(privacy_mgr);
                local_fetcher.set_tofu_store(tofu_store);
            }

            auto res = local_fetcher.fetch(req.uri, req.stop_token, req.override_opts);
            {
                std::lock_guard<std::mutex> lock(completed_mutex);
                completed.push_back(FetchCompletion{
                    req.request_id,
                    req.navigation_seq,
                    std::move(res)
                });
            }
            completed_cv.notify_one();
        }
    }
};

AsyncFetchPool::AsyncFetchPool(
    std::size_t worker_count,
    FetchOptions default_opts,
    std::shared_ptr<privacy::PrivacyManager> privacy_mgr,
    std::shared_ptr<TofuCertStore> tofu_store)
    : impl_(std::make_unique<Impl>(
          worker_count, std::move(default_opts), std::move(privacy_mgr), std::move(tofu_store))) {}

AsyncFetchPool::~AsyncFetchPool() = default;

void AsyncFetchPool::set_privacy_manager(std::shared_ptr<privacy::PrivacyManager> privacy_mgr) {
    std::lock_guard<std::mutex> lock(impl_->privacy_mutex);
    impl_->privacy_mgr = std::move(privacy_mgr);
}

void AsyncFetchPool::set_tofu_store(std::shared_ptr<TofuCertStore> tofu_store) {
    std::lock_guard<std::mutex> lock(impl_->privacy_mutex);
    impl_->tofu_store = std::move(tofu_store);
}

void AsyncFetchPool::enqueue(FetchRequest request) {
    {
        std::lock_guard<std::mutex> lock(impl_->queue_mutex);
        impl_->pending.push_back(std::move(request));
    }
    impl_->queue_cv.notify_one();
}

std::vector<FetchCompletion> AsyncFetchPool::drain_completed() {
    std::vector<FetchCompletion> out;
    std::lock_guard<std::mutex> lock(impl_->completed_mutex);
    out.swap(impl_->completed);
    return out;
}

std::vector<FetchCompletion> AsyncFetchPool::wait_and_drain() {
    std::vector<FetchCompletion> out;
    std::unique_lock<std::mutex> lock(impl_->completed_mutex);
    impl_->completed_cv.wait(lock, [this]() {
        return !impl_->completed.empty() || impl_->shutting_down;
    });
    out.swap(impl_->completed);
    return out;
}

} // namespace xanadu::net
