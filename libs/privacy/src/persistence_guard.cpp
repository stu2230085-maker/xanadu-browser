#include <xanadu/privacy/persistence_guard.hpp>

#include <xanadu/privacy/tor_policy.hpp>

namespace xanadu::privacy {

namespace {

bool uri_contains_onion_host(std::string_view uri) noexcept {
    const auto scheme_end = uri.find("://");
    if (scheme_end == std::string_view::npos) {
        return false;
    }
    std::string_view rest = uri.substr(scheme_end + 3);
    const auto path_start = rest.find_first_of("/?#");
    if (path_start != std::string_view::npos) {
        rest = rest.substr(0, path_start);
    }
    if (const auto at = rest.rfind('@'); at != std::string_view::npos) {
        rest = rest.substr(at + 1);
    }
    if (const auto colon = rest.rfind(':'); colon != std::string_view::npos && !rest.starts_with('[')) {
        rest = rest.substr(0, colon);
    }
    return is_onion_host(rest);
}

} // namespace

StorageScope PersistenceGuard::evaluate(const DocumentPrivacyContext& ctx) noexcept {
    const bool is_tor_sensitive =
        ctx.routed_via_tor ||
        ctx.ephemeral_tor_session ||
        is_onion_host(ctx.host) ||
        uri_contains_onion_host(ctx.canonical_uri);

    if (is_tor_sensitive && !ctx.user_opted_in_tor_persistence) {
        return StorageScope::EphemeralMemoryOnly;
    }
    return StorageScope::PersistentDisk;
}

} // namespace xanadu::privacy
