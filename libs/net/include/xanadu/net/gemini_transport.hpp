#pragma once

#include <xanadu/net/fetcher.hpp>
#include <xanadu/net/tofu_store.hpp>
#include <xanadu/privacy/privacy_manager.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace xanadu::net {

struct GeminiPeerCert {
    std::string fingerprint_sha256; // 64 lowercase hex chars
    std::string subject;
    std::string expires_at;
};

struct GeminiConnectConfig {
    std::string host;
    std::uint16_t port{1965};
    std::uint32_t connect_timeout_ms{10'000};
    std::uint32_t total_timeout_ms{30'000};
    std::optional<privacy::Socks5hEndpoint> proxy;
    std::string socks_username;
    std::string socks_password;
};

// Abstract raw TLS stream transport for Gemini (production: libcurl CONNECT_ONLY; tests: MockGeminiTransport).
class IGeminiTransport {
public:
    virtual ~IGeminiTransport() = default;

    [[nodiscard]] virtual Result<GeminiPeerCert, NetError> connect_tls(
        const GeminiConnectConfig& cfg,
        std::stop_token stop_token) = 0;

    [[nodiscard]] virtual Result<std::monostate, NetError> send_all(
        std::string_view payload,
        std::uint32_t timeout_ms,
        std::stop_token stop_token) = 0;

    [[nodiscard]] virtual Result<std::vector<std::uint8_t>, NetError> recv_all(
        std::size_t max_bytes,
        std::uint32_t timeout_ms,
        std::stop_token stop_token) = 0;

    virtual void close() noexcept = 0;
};

class GeminiClient {
public:
    using TransportFactory = std::function<std::unique_ptr<IGeminiTransport>()>;

    explicit GeminiClient(
        std::shared_ptr<privacy::PrivacyManager> privacy_mgr = nullptr,
        std::shared_ptr<TofuCertStore> tofu_store = nullptr,
        TransportFactory transport_factory = nullptr);

    [[nodiscard]] Result<FetchResponse, NetError> fetch(
        const ParsedUri& uri,
        const FetchOptions& opts = {},
        std::stop_token stop_token = {});

    [[nodiscard]] static std::unique_ptr<IGeminiTransport> create_curl_transport();

private:
    std::shared_ptr<privacy::PrivacyManager> privacy_mgr_;
    std::shared_ptr<TofuCertStore> tofu_store_;
    TransportFactory transport_factory_;
};

} // namespace xanadu::net
