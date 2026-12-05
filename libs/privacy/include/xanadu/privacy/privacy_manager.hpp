#pragma once

#include <xanadu/privacy/stream_isolation.hpp>
#include <xanadu/privacy/tor_control_client.hpp>
#include <xanadu/privacy/tor_policy.hpp>
#include <xanadu/privacy/tor_process_manager.hpp>
#include <xanadu/privacy/tracker_blocker.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

namespace xanadu::privacy {

struct PrivacyStats {
    std::uint64_t requests_tor{0};
    std::uint64_t requests_direct{0};
    std::uint64_t trackers_blocked{0};
    std::uint64_t fail_closed_blocks{0};
    std::uint64_t redirects_blocked{0};
    std::uint64_t newnym_rotations{0};
};

// Thread-safe facade coordinating TorPolicyEngine, StreamIsolationManager, TrackerBlocker,
// TorControlClient, and optional TorProcessManager.
class PrivacyManager {
public:
    explicit PrivacyManager(
        TorPolicyConfig policy_cfg = {},
        TorControlConfig control_cfg = {},
        bool load_builtin_trackers = true);

    [[nodiscard]] RouteDecision evaluate_request(
        std::string_view scheme,
        std::string_view host,
        const IsolationContext& isolation_ctx);

    [[nodiscard]] Result<std::monostate, PrivacyError> validate_redirect(
        std::string_view from_scheme,
        std::string_view from_host,
        std::string_view to_scheme,
        std::string_view to_host,
        bool routed_via_tor);

    // Rotates StreamIsolationManager epoch immediately and sends SIGNAL NEWNYM if ControlPort is reachable.
    [[nodiscard]] Result<std::uint64_t, TorControlError> rotate_identity(bool respect_cooldown = false);
    [[nodiscard]] int seconds_until_newnym_ready() const noexcept;
    [[nodiscard]] Result<TorBootstrapStatus, TorControlError> query_tor_status() const;

    void set_routing_mode(RoutingMode mode);
    [[nodiscard]] RoutingMode routing_mode() const noexcept;

    void set_tor_proxy(std::optional<Socks5hEndpoint> proxy);
    [[nodiscard]] std::optional<Socks5hEndpoint> tor_proxy() const;

    void set_control_config(TorControlConfig cfg);
    [[nodiscard]] TorControlConfig control_config() const;

    void set_tracker_blocking_enabled(bool enabled) noexcept;
    [[nodiscard]] bool tracker_blocking_enabled() const noexcept;
    void add_blocked_domain(std::string_view domain);

    [[nodiscard]] bool should_quantize_js_timers(bool routed_via_tor) const noexcept;
    [[nodiscard]] std::uint64_t current_isolation_epoch() const noexcept;
    [[nodiscard]] PrivacyStats stats() const noexcept;

    TorProcessManager& process_manager() noexcept { return process_manager_; }

private:
    mutable std::mutex mutex_;
    TorPolicyEngine policy_;
    StreamIsolationManager isolation_;
    TrackerBlocker blocker_;
    TorControlConfig control_cfg_;
    TorProcessManager process_manager_;
    std::optional<std::chrono::steady_clock::time_point> last_newnym_sent_;
    std::atomic<bool> tracker_blocking_enabled_{true};

    std::atomic<std::uint64_t> requests_tor_{0};
    std::atomic<std::uint64_t> requests_direct_{0};
    std::atomic<std::uint64_t> trackers_blocked_{0};
    std::atomic<std::uint64_t> fail_closed_blocks_{0};
    std::atomic<std::uint64_t> redirects_blocked_{0};
    std::atomic<std::uint64_t> newnym_rotations_{0};
};

} // namespace xanadu::privacy
