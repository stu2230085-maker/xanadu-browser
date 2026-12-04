#pragma once

#include <xanadu/foundation/result.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace xanadu::privacy {

enum class RoutingMode : std::uint8_t {
    Direct = 0,     // Clearnet direct; .onion STILL blocked Fail-Closed (never leaked to clearnet DNS)
    AutoOnion = 1,  // Clearnet direct, .onion forced through socks5h:// (default)
    TorOnly = 2     // All network traffic forced through socks5h://
};

enum class RouteAction : std::uint8_t {
    DirectClearnet = 0,
    ProxySocks5h = 1,
    BlockTracker = 2,
    BlockFailClosed = 3
};

enum class PrivacyError : std::uint8_t {
    EmptyEndpoint,
    InsecureProxySchemeRejected,
    InvalidHostOrPort,
    OnionRequiresTor,
    CrossBoundaryRedirectBlocked,
    InsecureDowngradeBlocked,
    DisallowedRedirectScheme
};

// Strongly typed Tor SOCKS5h endpoint. Rejects plain socks5://, socks4://, http:// at construction time
// so DNS resolution can NEVER leak outside the Tor tunnel.
class Socks5hEndpoint {
public:
    static Result<Socks5hEndpoint, PrivacyError> parse(std::string_view raw_uri);

    [[nodiscard]] const std::string& host() const noexcept { return host_; }
    [[nodiscard]] std::uint16_t port() const noexcept { return port_; }
    [[nodiscard]] std::string canonical_url() const;

    auto operator<=>(const Socks5hEndpoint&) const = default;

private:
    Socks5hEndpoint(std::string host, std::uint16_t port)
        : host_(std::move(host)), port_(port) {}

    std::string host_{"127.0.0.1"};
    std::uint16_t port_{9050};
};

struct NormalizedHeaders {
    std::string user_agent;
    std::string accept_language;
    bool strip_referer{true};
    bool disable_cookies{true};
};

struct TorPolicyConfig {
    RoutingMode mode{RoutingMode::AutoOnion};
    std::optional<Socks5hEndpoint> tor_proxy{Socks5hEndpoint::parse("socks5h://127.0.0.1:9050").value()};
    bool block_clearnet_to_onion_redirect{true};
    bool block_onion_to_clearnet_redirect{true};
    bool block_https_downgrade_under_tor{true};
    bool privacy_hardening_headers{true};
    std::unordered_map<std::string, RoutingMode> domain_overrides;
};

struct RouteDecision {
    RouteAction action{RouteAction::DirectClearnet};
    std::optional<Socks5hEndpoint> proxy;
    std::string socks_username;
    std::string socks_password;
    std::uint64_t isolation_epoch{0};
    bool strip_referer{false};
    bool normalize_headers{false};
    bool ephemeral_no_cookies{false};
    std::string block_reason;
};

[[nodiscard]] bool is_onion_host(std::string_view host) noexcept;
[[nodiscard]] NormalizedHeaders hardened_headers() noexcept;

class TorPolicyEngine {
public:
    explicit TorPolicyEngine(TorPolicyConfig cfg = {});

    [[nodiscard]] const TorPolicyConfig& config() const noexcept { return config_; }
    void set_config(TorPolicyConfig cfg) { config_ = std::move(cfg); }
    void set_mode(RoutingMode mode) noexcept { config_.mode = mode; }
    void set_proxy(std::optional<Socks5hEndpoint> proxy) { config_.tor_proxy = std::move(proxy); }

    [[nodiscard]] RouteDecision evaluate_route(std::string_view scheme, std::string_view host) const;

    [[nodiscard]] Result<std::monostate, PrivacyError> validate_redirect(
        std::string_view from_scheme,
        std::string_view from_host,
        std::string_view to_scheme,
        std::string_view to_host,
        bool routed_via_tor) const;

private:
    TorPolicyConfig config_;
};

} // namespace xanadu::privacy
