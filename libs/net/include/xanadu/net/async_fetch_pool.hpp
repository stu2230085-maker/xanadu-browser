#pragma once

#include <xanadu/net/fetcher.hpp>

#include <cstdint>
#include <memory>
#include <optional>
#include <stop_token>
#include <vector>

namespace xanadu::net {

struct FetchRequest {
    std::uint64_t request_id{0};
    std::uint64_t navigation_seq{0};
    ParsedUri uri;
    std::stop_token stop_token;
    std::optional<FetchOptions> override_opts;
};

struct FetchCompletion {
    std::uint64_t request_id{0};
    std::uint64_t navigation_seq{0};
    Result<FetchResponse, NetError> result;
};

// Thread-pool owning thread-local Fetcher instances so UI/main thread never blocks on network I/O.
class AsyncFetchPool {
public:
    explicit AsyncFetchPool(
        std::size_t worker_count = 2,
        FetchOptions default_opts = {},
        std::shared_ptr<privacy::PrivacyManager> privacy_mgr = nullptr,
        std::shared_ptr<TofuCertStore> tofu_store = nullptr);
    ~AsyncFetchPool();

    AsyncFetchPool(const AsyncFetchPool&) = delete;
    AsyncFetchPool& operator=(const AsyncFetchPool&) = delete;

    void set_privacy_manager(std::shared_ptr<privacy::PrivacyManager> privacy_mgr);
    void set_tofu_store(std::shared_ptr<TofuCertStore> tofu_store);

    void enqueue(FetchRequest request);

    // Non-blocking drain intended to be called at the start of each UI frame (or test loop).
    [[nodiscard]] std::vector<FetchCompletion> drain_completed();

    // Blocking wait for at least one completion (useful in CLI tools and deterministic tests).
    [[nodiscard]] std::vector<FetchCompletion> wait_and_drain();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace xanadu::net
