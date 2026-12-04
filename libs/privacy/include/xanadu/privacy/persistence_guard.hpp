#pragma once

#include <cstdint>
#include <string>

namespace xanadu::privacy {

enum class StorageScope : std::uint8_t {
    PersistentDisk = 0,       // Allowed to persist into SQLite on disk
    EphemeralMemoryOnly = 1,  // Allowed ONLY in volatile RAM (cleared on shutdown / NEWNYM)
    Denied = 2                // Must not be stored anywhere
};

struct DocumentPrivacyContext {
    std::string canonical_uri;
    std::string host;
    bool routed_via_tor{false};
    bool ephemeral_tor_session{false};
    bool user_opted_in_tor_persistence{false};
};

// Central type-level enforcement point preventing ephemeral Tor / .onion artifacts
// from ever leaking into disk SQLite tables (FTS5, TOFU, snapshots, session history).
class PersistenceGuard {
public:
    [[nodiscard]] static StorageScope evaluate(const DocumentPrivacyContext& ctx) noexcept;

    [[nodiscard]] static bool allow_disk_write(const DocumentPrivacyContext& ctx) noexcept {
        return evaluate(ctx) == StorageScope::PersistentDisk;
    }
};

} // namespace xanadu::privacy
