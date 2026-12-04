#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <xanadu/privacy/stream_isolation.hpp>
#include <xanadu/privacy/tor_policy.hpp>
#include <xanadu/privacy/tracker_blocker.hpp>

using namespace xanadu::privacy;

TEST_CASE("Socks5hEndpoint strictly enforces socks5h:// and rejects DNS-leaking schemes") {
    auto ok = Socks5hEndpoint::parse("SOCKS5H://127.0.0.1:9050");
    REQUIRE(ok.is_ok());
    CHECK(ok.value().host() == "127.0.0.1");
    CHECK(ok.value().port() == 9050);
    CHECK(ok.value().canonical_url() == "socks5h://127.0.0.1:9050");

    auto ipv6 = Socks5hEndpoint::parse("socks5h://[::1]:9150");
    REQUIRE(ipv6.is_ok());
    CHECK(ipv6.value().host() == "[::1]");
    CHECK(ipv6.value().port() == 9150);

    // socks5:// MUST be rejected because it resolves DNS locally
    CHECK(Socks5hEndpoint::parse("socks5://127.0.0.1:9050").error() == PrivacyError::InsecureProxySchemeRejected);
    CHECK(Socks5hEndpoint::parse("http://127.0.0.1:8080").error() == PrivacyError::InsecureProxySchemeRejected);
    CHECK(Socks5hEndpoint::parse("socks5h://127.0.0.1:0").error() == PrivacyError::InvalidHostOrPort);
    CHECK(Socks5hEndpoint::parse("").error() == PrivacyError::EmptyEndpoint);
}

TEST_CASE("TorPolicyEngine routing matrix, Fail-Closed guarantees, and redirect guards") {
    SUBCASE("AutoOnion routes .onion via Tor and clearnet direct") {
        TorPolicyEngine engine;
        auto clear = engine.evaluate_route("https", "example.com");
        CHECK(clear.action == RouteAction::DirectClearnet);

        auto onion = engine.evaluate_route("http", "duckduckgogg42xjoc72x3sjasowoarfbgcmvfimaftt6twagswzczad.onion");
        CHECK(onion.action == RouteAction::ProxySocks5h);
        REQUIRE(onion.proxy.has_value());
        CHECK(onion.proxy->canonical_url() == "socks5h://127.0.0.1:9050");
        CHECK(onion.strip_referer);
        CHECK(onion.normalize_headers);
        CHECK(onion.ephemeral_no_cookies);
    }

    SUBCASE("Fail-Closed: .onion under Direct mode or missing proxy NEVER falls back to clearnet") {
        TorPolicyConfig cfg;
        cfg.mode = RoutingMode::Direct;
        TorPolicyEngine direct_engine(cfg);
        CHECK(direct_engine.evaluate_route("http", "test.onion").action == RouteAction::BlockFailClosed);

        cfg.mode = RoutingMode::TorOnly;
        cfg.tor_proxy = std::nullopt;
        TorPolicyEngine unconfigured_engine(cfg);
        CHECK(unconfigured_engine.evaluate_route("https", "example.com").action == RouteAction::BlockFailClosed);
    }

    SUBCASE("Cross-boundary redirects and HTTPS->HTTP downgrades are blocked") {
        TorPolicyEngine engine;
        CHECK(engine.validate_redirect("https", "example.com", "http", "site.onion", false).error() ==
              PrivacyError::CrossBoundaryRedirectBlocked);
        CHECK(engine.validate_redirect("http", "site.onion", "https", "example.com", true).error() ==
              PrivacyError::CrossBoundaryRedirectBlocked);
        CHECK(engine.validate_redirect("https", "example.com", "http", "example.com", true).error() ==
              PrivacyError::InsecureDowngradeBlocked);
        CHECK(engine.validate_redirect("https", "example.com", "file", "", false).error() ==
              PrivacyError::DisallowedRedirectScheme);
        CHECK(engine.validate_redirect("https", "example.com", "https", "www.example.com", true).is_ok());
    }
}

TEST_CASE("StreamIsolationManager isolates credentials per tab/origin and rotates on NEWNYM") {
    StreamIsolationManager mgr;
    const auto tab1_a = mgr.credentials_for({1, "example.com"});
    const auto tab1_a_repeat = mgr.credentials_for({1, "EXAMPLE.COM."});
    const auto tab2_a = mgr.credentials_for({2, "example.com"});
    const auto tab1_b = mgr.credentials_for({1, "other.org"});

    CHECK(tab1_a.username == tab1_a_repeat.username);
    CHECK(tab1_a.username != tab2_a.username);
    CHECK(tab1_a.username != tab1_b.username);
    CHECK(tab1_a.username.size() < 255);
    CHECK(tab1_a.password.size() < 255);

    const auto old_epoch = mgr.current_epoch();
    const auto new_epoch = mgr.rotate_circuits();
    CHECK(new_epoch == old_epoch + 1);

    const auto tab1_a_rotated = mgr.credentials_for({1, "example.com"});
    CHECK(tab1_a_rotated.password != tab1_a.password);
    CHECK(tab1_a_rotated.epoch == new_epoch);
}

TEST_CASE("TrackerBlocker matches exact and subdomain suffixes without false positives") {
    TrackerBlocker blocker;
    blocker.load_builtin_defaults();
    blocker.load_rules_text(R"(
        # Custom rules (hosts, Adblock, plain)
        127.0.0.1 telemetry.vendor.test
        ||ads.example.org^
        pixel.metrics.example
    )");

    CHECK(blocker.rule_count() >= 20);
    CHECK(blocker.is_blocked("doubleclick.net"));
    CHECK(blocker.is_blocked("ad.sub.doubleclick.net"));
    CHECK(blocker.is_blocked("SUB.ADS.EXAMPLE.ORG."));
    CHECK(blocker.is_blocked("telemetry.vendor.test"));
    CHECK(blocker.is_blocked("v2.pixel.metrics.example"));

    // Must NOT false-positive on suffix-only string overlap without dot boundary
    CHECK_FALSE(blocker.is_blocked("notdoubleclick.net"));
    CHECK_FALSE(blocker.is_blocked("example.org"));
    CHECK_FALSE(blocker.is_blocked("en.wikipedia.org"));

    blocker.set_enabled(false);
    CHECK_FALSE(blocker.is_blocked("doubleclick.net"));
}
