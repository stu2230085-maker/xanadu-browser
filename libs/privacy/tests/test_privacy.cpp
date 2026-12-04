#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <xanadu/privacy/persistence_guard.hpp>
#include <xanadu/privacy/privacy_manager.hpp>
#include <xanadu/privacy/stream_isolation.hpp>
#include <xanadu/privacy/tor_control_client.hpp>
#include <xanadu/privacy/tor_policy.hpp>
#include <xanadu/privacy/tracker_blocker.hpp>
#include <xanadu/test_support/mock_tor_control_server.hpp>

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

TEST_CASE("TorControlClient authenticates via SAFECOOKIE, queries GETINFO, and sends NEWNYM") {
    xanadu::test_support::MockTorControlServer server(/*tamper_server_hash=*/false);
    REQUIRE(server.port() != 0);

    TorControlConfig cfg;
    cfg.host = "127.0.0.1";
    cfg.port = server.port();
    cfg.timeout_ms = 2000;

    TorControlClient client(cfg);
    auto conn = client.connect_and_authenticate();
    REQUIRE(conn.is_ok());
    CHECK(client.is_connected());
    CHECK(server.auth_successes() == 1);

    auto boot = client.get_bootstrap_status();
    REQUIRE(boot.is_ok());
    CHECK(boot.value().connected);
    CHECK(boot.value().progress == 100);
    CHECK(boot.value().tag == "done");
    CHECK(boot.value().summary == "Done");

    auto circuits = client.get_circuits();
    REQUIRE(circuits.is_ok());
    REQUIRE(circuits.value().size() == 2);
    CHECK(circuits.value()[0].id == "1");
    CHECK(circuits.value()[0].status == "BUILT");
    CHECK(circuits.value()[1].id == "2");

    auto newnym = client.signal_newnym(/*respect_cooldown=*/true);
    REQUIRE(newnym.is_ok());
    CHECK(server.newnym_count() == 1);
    CHECK(client.seconds_until_newnym_ready() > 0);

    // Calling again immediately with respect_cooldown=true must return RateLimited.
    auto limited = client.signal_newnym(/*respect_cooldown=*/true);
    REQUIRE(limited.is_err());
    CHECK(limited.error() == TorControlError::RateLimited);
}

TEST_CASE("TorControlClient rejects tampered SAFECOOKIE SERVERHASH without sending AUTHENTICATE") {
    xanadu::test_support::MockTorControlServer mitm_server(/*tamper_server_hash=*/true);
    REQUIRE(mitm_server.port() != 0);

    TorControlConfig cfg;
    cfg.host = "127.0.0.1";
    cfg.port = mitm_server.port();
    cfg.timeout_ms = 2000;

    TorControlClient client(cfg);
    auto conn = client.connect_and_authenticate();
    REQUIRE(conn.is_err());
    CHECK(conn.error() == TorControlError::ServerHashMismatch);
    CHECK_FALSE(client.is_connected());
    // Client aborted before sending AUTHENTICATE, preventing cookie oracle leakage.
    CHECK(mitm_server.auth_attempts() == 0);
}

TEST_CASE("PrivacyManager coordinates tracker blocking, stream isolation, and NEWNYM rotation") {
    xanadu::test_support::MockTorControlServer server(/*tamper_server_hash=*/false);
    REQUIRE(server.port() != 0);

    TorPolicyConfig policy_cfg;
    policy_cfg.mode = RoutingMode::AutoOnion;
    TorControlConfig control_cfg;
    control_cfg.host = "127.0.0.1";
    control_cfg.port = server.port();

    PrivacyManager mgr(policy_cfg, control_cfg, true);

    const auto blocked = mgr.evaluate_request("https", "stats.doubleclick.net", {1, "example.com"});
    CHECK(blocked.action == RouteAction::BlockTracker);

    const auto onion1 = mgr.evaluate_request(
        "http", "duckduckgogg42xjoc72x3sjasowoarfbgcmvfimaftt6twagswzczad.onion", {1, "ddg.onion"});
    CHECK(onion1.action == RouteAction::ProxySocks5h);
    CHECK(onion1.isolation_epoch == 1);

    auto rotated = mgr.rotate_identity();
    REQUIRE(rotated.is_ok());
    CHECK(rotated.value() == 2);
    CHECK(server.newnym_count() == 1);

    const auto onion2 = mgr.evaluate_request(
        "http", "duckduckgogg42xjoc72x3sjasowoarfbgcmvfimaftt6twagswzczad.onion", {1, "ddg.onion"});
    CHECK(onion2.isolation_epoch == 2);
    CHECK(onion2.socks_password != onion1.socks_password);

    const auto st = mgr.stats();
    CHECK(st.trackers_blocked == 1);
    CHECK(st.requests_tor == 2);
    CHECK(st.newnym_rotations == 1);
}

TEST_CASE("PersistenceGuard blocks disk writes for ephemeral Tor and .onion unless opted in") {
    DocumentPrivacyContext clearnet;
    clearnet.canonical_uri = "https://example.org/doc";
    clearnet.host = "example.org";
    CHECK(PersistenceGuard::evaluate(clearnet) == StorageScope::PersistentDisk);
    CHECK(PersistenceGuard::allow_disk_write(clearnet));

    DocumentPrivacyContext onion;
    onion.canonical_uri = "http://duckduckgogg42xjoc72x3sjasowoarfbgcmvfimaftt6twagswzczad.onion/";
    onion.host = "duckduckgogg42xjoc72x3sjasowoarfbgcmvfimaftt6twagswzczad.onion";
    CHECK(PersistenceGuard::evaluate(onion) == StorageScope::EphemeralMemoryOnly);
    CHECK_FALSE(PersistenceGuard::allow_disk_write(onion));

    DocumentPrivacyContext tor_clearnet = clearnet;
    tor_clearnet.routed_via_tor = true;
    CHECK(PersistenceGuard::evaluate(tor_clearnet) == StorageScope::EphemeralMemoryOnly);
    CHECK_FALSE(PersistenceGuard::allow_disk_write(tor_clearnet));

    onion.user_opted_in_tor_persistence = true;
    CHECK(PersistenceGuard::evaluate(onion) == StorageScope::PersistentDisk);
    CHECK(PersistenceGuard::allow_disk_write(onion));
}


