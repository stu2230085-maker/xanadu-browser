#pragma once

#include <xanadu/core/span.hpp>
#include <xanadu/foundation/result.hpp>
#include <xanadu/privacy/persistence_guard.hpp>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

namespace xanadu::net {

enum class TofuStatus : std::uint8_t {
    FirstUsePinned = 0,
    Matched = 1,
    Mismatch = 2
};

struct TofuRecord {
    std::string host;
    std::uint16_t port{1965};
    std::string fingerprint_sha256; // 64 lowercase hex chars
    std::string subject;
    std::string expires_at;
    std::int64_t first_seen_ms{0};
    std::int64_t last_seen_ms{0};
    bool ephemeral_ram_only{false};
};

struct TofuCheckResult {
    TofuStatus status{TofuStatus::FirstUsePinned};
    TofuRecord observed;
    std::optional<TofuRecord> expected; // Populated when status == TofuStatus::Mismatch
};

// Thread-safe Trust-On-First-Use certificate store for Gemini TLS.
// Persists clearnet pins into SQLite `tofu_certs`, while keeping ephemeral Tor / .onion pins
// strictly in volatile RAM (never written to disk unless user explicitly opts in).
class TofuCertStore {
public:
    static Result<TofuCertStore, core::CoreError> open(const std::filesystem::path& db_path);

    ~TofuCertStore();
    TofuCertStore(TofuCertStore&&) noexcept;
    TofuCertStore& operator=(TofuCertStore&&) noexcept;

    TofuCertStore(const TofuCertStore&) = delete;
    TofuCertStore& operator=(const TofuCertStore&) = delete;

    [[nodiscard]] Result<TofuCheckResult, core::CoreError> verify_or_pin(
        std::string_view host,
        std::uint16_t port,
        std::string_view fingerprint_sha256,
        std::string_view subject,
        std::string_view expires_at,
        const privacy::DocumentPrivacyContext& privacy_ctx);

    Result<std::monostate, core::CoreError> trust_new_fingerprint(
        const TofuRecord& new_record,
        const privacy::DocumentPrivacyContext& privacy_ctx);

    [[nodiscard]] std::optional<TofuRecord> lookup(
        std::string_view host,
        std::uint16_t port,
        const privacy::DocumentPrivacyContext& privacy_ctx) const;

    void clear_ephemeral_pins() noexcept;
    [[nodiscard]] std::size_t persisted_pin_count() const;

private:
    struct Impl;
    explicit TofuCertStore(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

} // namespace xanadu::net
