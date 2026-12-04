#include <xanadu/privacy/stream_isolation.hpp>

#include <xanadu/foundation/crypto_sha256.hpp>

#include <algorithm>
#include <cctype>

namespace xanadu::privacy {

namespace {

std::string normalize_domain(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    while (!out.empty() && out.back() == '.') {
        out.pop_back();
    }
    return out;
}

} // namespace

StreamIsolationManager::StreamIsolationManager() {
    (void)foundation::crypto::secure_random_bytes(session_salt_);
}

SocksCredentials StreamIsolationManager::credentials_for(const IsolationContext& ctx) const {
    const std::string domain = normalize_domain(ctx.first_party_domain);
    const std::string msg = std::to_string(ctx.tab_id) + "|" + domain;
    const auto mac = foundation::crypto::hmac_sha256(
        session_salt_,
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(msg.data()), msg.size()));

    // First 8 bytes -> 16 lowercase hex chars; total username length ~25-40 bytes (< 255 RFC 1929 limit)
    const std::string tag = foundation::crypto::to_hex_lower(std::span<const std::uint8_t>(mac.data(), 8));
    const std::uint64_t ep = epoch_.load(std::memory_order_acquire);

    return SocksCredentials{
        "xnd-" + std::to_string(ctx.tab_id) + "-" + tag,
        "ep-" + std::to_string(ep),
        ep
    };
}

std::uint64_t StreamIsolationManager::rotate_circuits() noexcept {
    return epoch_.fetch_add(1, std::memory_order_acq_rel) + 1;
}

std::uint64_t StreamIsolationManager::current_epoch() const noexcept {
    return epoch_.load(std::memory_order_acquire);
}

} // namespace xanadu::privacy
