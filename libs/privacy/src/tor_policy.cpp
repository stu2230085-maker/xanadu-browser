#include <xanadu/privacy/tor_policy.hpp>

#include <algorithm>
#include <cctype>
#include <charconv>

namespace xanadu::privacy {

namespace {

std::string to_lower_ascii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

std::string_view trim_ascii(std::string_view sv) noexcept {
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front())) != 0) sv.remove_prefix(1);
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back())) != 0) sv.remove_suffix(1);
    return sv;
}

bool is_network_scheme(std::string_view lower_scheme) noexcept {
    return lower_scheme == "https" || lower_scheme == "http" ||
           lower_scheme == "gopher" || lower_scheme == "gophers" ||
           lower_scheme == "gemini";
}

} // namespace

bool is_onion_host(std::string_view host) noexcept {
    host = trim_ascii(host);
    while (!host.empty() && host.back() == '.') {
        host.remove_suffix(1);
    }
    if (host.size() < 5) return false;
    const std::string low = to_lower_ascii(host);
    return low == "onion" || low.ends_with(".onion");
}

NormalizedHeaders hardened_headers() noexcept {
    return NormalizedHeaders{
        "Mozilla/5.0 (Windows NT 10.0; rv:128.0) Gecko/20100101 Firefox/128.0",
        "en-US,en;q=0.5",
        true,
        true
    };
}

Result<Socks5hEndpoint, PrivacyError> Socks5hEndpoint::parse(std::string_view raw_uri) {
    raw_uri = trim_ascii(raw_uri);
    if (raw_uri.empty()) {
        return make_err(PrivacyError::EmptyEndpoint);
    }
    const std::size_t sep = raw_uri.find("://");
    if (sep == std::string_view::npos) {
        return make_err(PrivacyError::InsecureProxySchemeRejected);
    }
    const std::string scheme = to_lower_ascii(raw_uri.substr(0, sep));
    if (scheme != "socks5h") {
        // Strictly reject socks5:// (leaks DNS), socks4://, http://, etc.
        return make_err(PrivacyError::InsecureProxySchemeRejected);
    }

    std::string_view authority = raw_uri.substr(sep + 3);
    if (const std::size_t slash = authority.find('/'); slash != std::string_view::npos) {
        authority = authority.substr(0, slash);
    }
    if (authority.empty()) {
        return make_err(PrivacyError::InvalidHostOrPort);
    }

    std::string_view host_part;
    std::string_view port_part;
    if (authority.front() == '[') {
        const std::size_t close = authority.find(']');
        if (close == std::string_view::npos || close + 1 >= authority.size() || authority[close + 1] != ':') {
            return make_err(PrivacyError::InvalidHostOrPort);
        }
        host_part = authority.substr(0, close + 1);
        port_part = authority.substr(close + 2);
    } else {
        const std::size_t colon = authority.rfind(':');
        if (colon == std::string_view::npos) {
            return make_err(PrivacyError::InvalidHostOrPort);
        }
        host_part = authority.substr(0, colon);
        port_part = authority.substr(colon + 1);
    }

    if (host_part.empty() || port_part.empty()) {
        return make_err(PrivacyError::InvalidHostOrPort);
    }

    std::uint32_t port_num = 0;
    const auto [ptr, ec] = std::from_chars(port_part.data(), port_part.data() + port_part.size(), port_num);
    if (ec != std::errc{} || ptr != port_part.data() + port_part.size() || port_num == 0 || port_num > 65535) {
        return make_err(PrivacyError::InvalidHostOrPort);
    }

    return Socks5hEndpoint(to_lower_ascii(host_part), static_cast<std::uint16_t>(port_num));
}

std::string Socks5hEndpoint::canonical_url() const {
    return "socks5h://" + host_ + ":" + std::to_string(port_);
}

TorPolicyEngine::TorPolicyEngine(TorPolicyConfig cfg) : config_(std::move(cfg)) {}

RouteDecision TorPolicyEngine::evaluate_route(std::string_view scheme, std::string_view host) const {
    RouteDecision d;
    const std::string low_scheme = to_lower_ascii(scheme);
    if (!is_network_scheme(low_scheme)) {
        d.action = RouteAction::DirectClearnet;
        return d;
    }

    const std::string low_host = to_lower_ascii(host);
    const bool onion = is_onion_host(low_host);

    RoutingMode effective_mode = config_.mode;
    if (auto it = config_.domain_overrides.find(low_host); it != config_.domain_overrides.end()) {
        effective_mode = it->second;
    }

    const bool must_use_tor = onion || (effective_mode == RoutingMode::TorOnly);
    if (must_use_tor) {
        // Fail-Closed: if .onion is requested while mode is Direct or proxy is unconfigured, NEVER fall back to clearnet
        if (onion && effective_mode == RoutingMode::Direct) {
            d.action = RouteAction::BlockFailClosed;
            d.block_reason = "Fail-Closed: .onion address blocked while Tor routing is disabled";
            return d;
        }
        if (!config_.tor_proxy.has_value()) {
            d.action = RouteAction::BlockFailClosed;
            d.block_reason = "Fail-Closed: Tor SOCKS5h proxy endpoint is not configured";
            return d;
        }
        d.action = RouteAction::ProxySocks5h;
        d.proxy = config_.tor_proxy;
        d.strip_referer = true;
        d.normalize_headers = config_.privacy_hardening_headers;
        d.ephemeral_no_cookies = true;
        return d;
    }

    d.action = RouteAction::DirectClearnet;
    d.strip_referer = false;
    d.normalize_headers = false;
    d.ephemeral_no_cookies = false;
    return d;
}

Result<std::monostate, PrivacyError> TorPolicyEngine::validate_redirect(
    std::string_view from_scheme,
    std::string_view from_host,
    std::string_view to_scheme,
    std::string_view to_host,
    bool routed_via_tor) const {

    const std::string low_from_s = to_lower_ascii(from_scheme);
    const std::string low_to_s = to_lower_ascii(to_scheme);
    if (!is_network_scheme(low_to_s)) {
        return make_err(PrivacyError::DisallowedRedirectScheme);
    }

    const bool from_onion = is_onion_host(from_host);
    const bool to_onion = is_onion_host(to_host);
    if (!from_onion && to_onion && config_.block_clearnet_to_onion_redirect) {
        return make_err(PrivacyError::CrossBoundaryRedirectBlocked);
    }
    if (from_onion && !to_onion && config_.block_onion_to_clearnet_redirect) {
        return make_err(PrivacyError::CrossBoundaryRedirectBlocked);
    }

    const bool from_tls = (low_from_s == "https" || low_from_s == "gemini" || low_from_s == "gophers");
    const bool to_plain = (low_to_s == "http" || low_to_s == "gopher");
    if (routed_via_tor && !to_onion && config_.block_https_downgrade_under_tor &&
        from_tls && to_plain) {
        return make_err(PrivacyError::InsecureDowngradeBlocked);
    }

    return std::monostate{};
}

} // namespace xanadu::privacy
