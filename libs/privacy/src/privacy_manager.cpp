#include <xanadu/privacy/privacy_manager.hpp>

namespace xanadu::privacy {

PrivacyManager::PrivacyManager(
    TorPolicyConfig policy_cfg,
    TorControlConfig control_cfg,
    bool load_builtin_trackers)
    : policy_(std::move(policy_cfg)),
      control_cfg_(std::move(control_cfg)) {
    if (load_builtin_trackers) {
        blocker_.load_builtin_defaults();
    }
}

RouteDecision PrivacyManager::evaluate_request(
    std::string_view scheme,
    std::string_view host,
    const IsolationContext& isolation_ctx) {
    if (tracker_blocking_enabled_.load(std::memory_order_acquire)) {
        bool blocked = false;
        {
            std::lock_guard lock(mutex_);
            blocked = blocker_.is_blocked(host);
        }
        if (blocked) {
            trackers_blocked_.fetch_add(1, std::memory_order_relaxed);
            RouteDecision d;
            d.action = RouteAction::BlockTracker;
            d.block_reason = "Blocked known tracker host: " + std::string(host);
            return d;
        }
    }

    RouteDecision decision;
    {
        std::lock_guard lock(mutex_);
        decision = policy_.evaluate_route(scheme, host);
    }

    if (decision.action == RouteAction::ProxySocks5h) {
        const auto creds = isolation_.credentials_for(isolation_ctx);
        decision.socks_username = creds.username;
        decision.socks_password = creds.password;
        decision.isolation_epoch = creds.epoch;
        requests_tor_.fetch_add(1, std::memory_order_relaxed);
    } else if (decision.action == RouteAction::BlockFailClosed) {
        fail_closed_blocks_.fetch_add(1, std::memory_order_relaxed);
    } else if (decision.action == RouteAction::DirectClearnet) {
        requests_direct_.fetch_add(1, std::memory_order_relaxed);
    }

    return decision;
}

Result<std::monostate, PrivacyError> PrivacyManager::validate_redirect(
    std::string_view from_scheme,
    std::string_view from_host,
    std::string_view to_scheme,
    std::string_view to_host,
    bool routed_via_tor) {
    Result<std::monostate, PrivacyError> res{std::monostate{}};
    {
        std::lock_guard lock(mutex_);
        res = policy_.validate_redirect(from_scheme, from_host, to_scheme, to_host, routed_via_tor);
    }
    if (res.is_err()) {
        redirects_blocked_.fetch_add(1, std::memory_order_relaxed);
    }
    return res;
}

int PrivacyManager::seconds_until_newnym_ready() const noexcept {
    std::lock_guard lock(mutex_);
    if (!last_newnym_sent_.has_value()) {
        return 0;
    }
    const auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::steady_clock::now() - *last_newnym_sent_).count();
    if (elapsed >= 10) {
        return 0;
    }
    return static_cast<int>(10 - elapsed);
}

Result<std::uint64_t, TorControlError> PrivacyManager::rotate_identity(bool respect_cooldown) {
    // Always bump local isolation epoch first so new requests immediately get fresh SOCKS5 auth credentials.
    const std::uint64_t new_epoch = isolation_.rotate_circuits();
    newnym_rotations_.fetch_add(1, std::memory_order_relaxed);

    TorControlConfig cfg;
    {
        std::lock_guard lock(mutex_);
        if (respect_cooldown && last_newnym_sent_.has_value()) {
            const auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::steady_clock::now() - *last_newnym_sent_).count();
            if (elapsed < 10) {
                return make_err(TorControlError::RateLimited);
            }
        }
        cfg = control_cfg_;
    }

    TorControlClient client(cfg);
    if (auto conn = client.connect_and_authenticate(); conn.is_err()) {
        return make_err(conn.error());
    }
    if (auto sig = client.signal_newnym(false); sig.is_err()) {
        return make_err(sig.error());
    }
    {
        std::lock_guard lock(mutex_);
        last_newnym_sent_ = std::chrono::steady_clock::now();
    }
    return new_epoch;
}

Result<TorBootstrapStatus, TorControlError> PrivacyManager::query_tor_status() const {
    TorControlConfig cfg;
    {
        std::lock_guard lock(mutex_);
        cfg = control_cfg_;
    }
    TorControlClient client(cfg);
    if (auto conn = client.connect_and_authenticate(); conn.is_err()) {
        return make_err(conn.error());
    }
    return client.get_bootstrap_status();
}

void PrivacyManager::set_routing_mode(RoutingMode mode) {
    std::lock_guard lock(mutex_);
    policy_.set_mode(mode);
}

RoutingMode PrivacyManager::routing_mode() const noexcept {
    std::lock_guard lock(mutex_);
    return policy_.config().mode;
}

void PrivacyManager::set_tor_proxy(std::optional<Socks5hEndpoint> proxy) {
    std::lock_guard lock(mutex_);
    policy_.set_proxy(std::move(proxy));
}

std::optional<Socks5hEndpoint> PrivacyManager::tor_proxy() const {
    std::lock_guard lock(mutex_);
    return policy_.config().tor_proxy;
}

void PrivacyManager::set_control_config(TorControlConfig cfg) {
    std::lock_guard lock(mutex_);
    control_cfg_ = std::move(cfg);
}

TorControlConfig PrivacyManager::control_config() const {
    std::lock_guard lock(mutex_);
    return control_cfg_;
}

void PrivacyManager::set_tracker_blocking_enabled(bool enabled) noexcept {
    tracker_blocking_enabled_.store(enabled, std::memory_order_release);
}

bool PrivacyManager::tracker_blocking_enabled() const noexcept {
    return tracker_blocking_enabled_.load(std::memory_order_acquire);
}

void PrivacyManager::add_blocked_domain(std::string_view domain) {
    std::lock_guard lock(mutex_);
    blocker_.load_rules_text(domain);
}

bool PrivacyManager::should_quantize_js_timers(bool routed_via_tor) const noexcept {
    std::lock_guard lock(mutex_);
    return routed_via_tor || policy_.config().mode == RoutingMode::TorOnly;
}

std::uint64_t PrivacyManager::current_isolation_epoch() const noexcept {
    return isolation_.current_epoch();
}

PrivacyStats PrivacyManager::stats() const noexcept {
    return PrivacyStats{
        requests_tor_.load(std::memory_order_relaxed),
        requests_direct_.load(std::memory_order_relaxed),
        trackers_blocked_.load(std::memory_order_relaxed),
        fail_closed_blocks_.load(std::memory_order_relaxed),
        redirects_blocked_.load(std::memory_order_relaxed),
        newnym_rotations_.load(std::memory_order_relaxed),
    };
}

} // namespace xanadu::privacy
