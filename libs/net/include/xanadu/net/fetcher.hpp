#pragma once

#include <xanadu/foundation/result.hpp>
#include <xanadu/net/tofu_store.hpp>
#include <xanadu/net/uri.hpp>
#include <xanadu/privacy/privacy_manager.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <vector>

namespace xanadu::net {

struct FetchOptions {
    std::size_t max_body_bytes{10 * 1024 * 1024}; // 10 MiB safety cap
    std::uint32_t connect_timeout_ms{10'000};
    std::uint32_t total_timeout_ms{30'000};
    bool reject_binary_content{true};
    int max_redirects{5};
    std::string user_agent{"xanadu-browser/0.1 (+https://github.com/stu2230085-maker/xanadu-browser)"};
    std::string referer;
    privacy::IsolationContext isolation{};
    bool user_opted_in_tor_persistence{false};
};

struct FetchResponse {
    ParsedUri final_uri;
    int status_code{200};
    std::string mime_type;      // Lowercased, e.g. "text/html", "text/gopher-menu", "text/gemini", "text/plain"
    std::string header_charset; // Extracted from Content-Type charset=..., if present
    std::string gemini_meta;    // Gemini status 10/11 prompt or raw meta header
    std::vector<std::uint8_t> raw_bytes;
    bool is_valid_utf8{false};
    bool routed_via_tor{false};
    std::uint64_t tor_isolation_epoch{0};
};

enum class NetErrorKind : std::uint8_t {
    InvalidUri,
    ConnectionFailed,
    TlsError,
    Timeout,
    Cancelled,
    ResponseTooLarge,
    UnsupportedBinaryContent,
    FileNotFound,
    LocalXanaduNotFound,
    HttpError,
    TorProxyUnavailable,
    OnionRequiresTor,
    TrackerBlocked,
    CrossBoundaryRedirectBlocked,
    InsecureDowngradeBlocked,
    GeminiTofuMismatch,
    GeminiClientCertRequired,
    GeminiProtocolError,
    InternalError
};

struct NetError {
    NetErrorKind kind{NetErrorKind::InternalError};
    std::string message;
    int os_or_curl_code{0};
    std::optional<TofuCheckResult> tofu_mismatch{};
};

// Process-wide RAII guard for libcurl initialization. Construct once on the main thread before spawning workers.
class CurlGlobalGuard {
public:
    CurlGlobalGuard();
    ~CurlGlobalGuard();
    CurlGlobalGuard(const CurlGlobalGuard&) = delete;
    CurlGlobalGuard& operator=(const CurlGlobalGuard&) = delete;
};

class Fetcher {
public:
    using LocalXanaduLoader = std::function<Result<FetchResponse, NetError>(const ParsedUri&)>;

    explicit Fetcher(
        FetchOptions defaults = {},
        std::shared_ptr<privacy::PrivacyManager> privacy_mgr = nullptr,
        std::shared_ptr<TofuCertStore> tofu_store = nullptr);
    ~Fetcher();
    Fetcher(Fetcher&&) noexcept;
    Fetcher& operator=(Fetcher&&) noexcept;

    Fetcher(const Fetcher&) = delete;
    Fetcher& operator=(const Fetcher&) = delete;

    void set_xanadu_loader(LocalXanaduLoader loader);
    void set_privacy_manager(std::shared_ptr<privacy::PrivacyManager> privacy_mgr);
    void set_tofu_store(std::shared_ptr<TofuCertStore> tofu_store);

    [[nodiscard]] Result<FetchResponse, NetError> fetch(
        const ParsedUri& uri,
        std::stop_token stop_token = {},
        std::optional<FetchOptions> override_opts = std::nullopt);

    [[nodiscard]] static bool is_valid_utf8_bytes(const std::vector<std::uint8_t>& bytes) noexcept;
    [[nodiscard]] static bool looks_like_binary(const std::vector<std::uint8_t>& bytes) noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace xanadu::net
