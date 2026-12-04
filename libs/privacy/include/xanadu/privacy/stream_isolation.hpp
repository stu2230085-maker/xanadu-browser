#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <string>
#include <string_view>

namespace xanadu::privacy {

struct IsolationContext {
    std::uint64_t tab_id{0};
    std::string first_party_domain;
};

struct SocksCredentials {
    std::string username; // <= 64 bytes (well under RFC 1929 255-byte limit)
    std::string password; // Encodes current circuit epoch so NEWNYM forces fresh circuits
    std::uint64_t epoch{1};
};

// Generates per-(tab_id, first_party_domain, circuit_epoch) SOCKS5 auth credentials
// for Tor's IsolateSOCKSAuth stream isolation. Thread-safe for concurrent worker lookups.
class StreamIsolationManager {
public:
    StreamIsolationManager();

    [[nodiscard]] SocksCredentials credentials_for(const IsolationContext& ctx) const;

    // Increments the global circuit epoch (called alongside Tor SIGNAL NEWNYM).
    std::uint64_t rotate_circuits() noexcept;
    [[nodiscard]] std::uint64_t current_epoch() const noexcept;

private:
    std::array<std::uint8_t, 32> session_salt_{};
    std::atomic<std::uint64_t> epoch_{1};
};

} // namespace xanadu::privacy
