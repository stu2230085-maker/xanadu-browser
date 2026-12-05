#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <xanadu/net/fetcher.hpp>
#include <xanadu/privacy/privacy_manager.hpp>
#include <xanadu/test_support/mock_socks5_server.hpp>

#include <cstdlib>
#include <memory>
#include <cstring>

using namespace xanadu::net;
using namespace xanadu::privacy;

namespace {

constexpr const char* kOnionHost =
    "duckduckgogg42xjoc72x3sjasowoarfbgcmvfimaftt6twagswzczad.onion";

} // namespace

TEST_CASE("Fetcher sends ATYP=0x03 remote domain over socks5h, strips Referer, and normalizes headers") {
    CurlGlobalGuard curl_guard;
    xanadu::test_support::MockSocks5Server socks;
    REQUIRE(socks.port() != 0);

    TorPolicyConfig policy_cfg;
    policy_cfg.mode = RoutingMode::AutoOnion;
    policy_cfg.tor_proxy = Socks5hEndpoint::parse(socks.socks5h_url()).value();
    auto pm = std::make_shared<PrivacyManager>(policy_cfg, TorControlConfig{}, true);

    Fetcher fetcher(FetchOptions{}, pm);
    FetchOptions opts;
    opts.isolation = {1, kOnionHost};
    opts.referer = "https://clearnet-secret.example/private";

    const auto uri = parse_uri(std::string("http://") + kOnionHost + "/search").value();
    auto res = fetcher.fetch(uri, {}, opts);
    REQUIRE(res.is_ok());
    CHECK(res.value().routed_via_tor);
    CHECK(res.value().status_code == 200);

    const auto recorded = socks.recorded_requests();
    REQUIRE(recorded.size() == 1);
    // CRITICAL: ATYP MUST be 0x03 (DOMAINNAME), proving zero local DNS resolution!
    CHECK(recorded[0].atyp == 0x03);
    CHECK(recorded[0].target_host == kOnionHost);
    CHECK(recorded[0].target_port == 80);
    CHECK_FALSE(recorded[0].username.empty());
    CHECK_FALSE(recorded[0].password.empty());
    // Referer MUST be stripped, hardened Accept-Language MUST be present
    CHECK(recorded[0].raw_http_request.find("clearnet-secret.example") == std::string::npos);
    CHECK(recorded[0].raw_http_request.find("Accept-Language: en-US,en;q=0.5") != std::string::npos);
}

TEST_CASE("Fetcher isolates SOCKS5 credentials by tab/origin and rotates password on NEWNYM") {
    CurlGlobalGuard curl_guard;
    xanadu::test_support::MockSocks5Server socks;
    REQUIRE(socks.port() != 0);

    TorPolicyConfig policy_cfg;
    policy_cfg.mode = RoutingMode::TorOnly;
    policy_cfg.tor_proxy = Socks5hEndpoint::parse(socks.socks5h_url()).value();
    auto pm = std::make_shared<PrivacyManager>(policy_cfg, TorControlConfig{}, true);

    Fetcher fetcher(FetchOptions{}, pm);
    const auto uri = parse_uri("http://example.test/").value();

    FetchOptions tab1_opts;
    tab1_opts.isolation = {1, "example.test"};
    REQUIRE(fetcher.fetch(uri, {}, tab1_opts).is_ok());

    FetchOptions tab2_opts;
    tab2_opts.isolation = {2, "example.test"};
    REQUIRE(fetcher.fetch(uri, {}, tab2_opts).is_ok());

    // Bump epoch (even without live ControlPort, local epoch increments immediately)
    (void)pm->rotate_identity();
    REQUIRE(fetcher.fetch(uri, {}, tab1_opts).is_ok());

    const auto recorded = socks.recorded_requests();
    REQUIRE(recorded.size() == 3);
    CHECK(recorded[0].atyp == 0x03);
    CHECK(recorded[1].atyp == 0x03);
    CHECK(recorded[2].atyp == 0x03);
    // Different tabs -> different SOCKS5 usernames (IsolateSOCKSAuth)
    CHECK(recorded[0].username != recorded[1].username);
    // Same tab after NEWNYM -> same username, DIFFERENT password (new circuit epoch)
    CHECK(recorded[0].username == recorded[2].username);
    CHECK(recorded[0].password != recorded[2].password);
}

TEST_CASE("Fetcher fails closed when Tor proxy is unavailable or .onion requested without Tor") {
    CurlGlobalGuard curl_guard;

    // 1. Unreachable Tor proxy port in TorOnly mode -> TorProxyUnavailable (never direct fallback)
    TorPolicyConfig policy_cfg;
    policy_cfg.mode = RoutingMode::TorOnly;
    policy_cfg.tor_proxy = Socks5hEndpoint::parse("socks5h://127.0.0.1:1").value();
    auto pm = std::make_shared<PrivacyManager>(policy_cfg, TorControlConfig{}, true);

    FetchOptions fast_opts;
    fast_opts.connect_timeout_ms = 1000;
    fast_opts.total_timeout_ms = 1500;
    Fetcher fetcher(fast_opts, pm);

    const auto uri = parse_uri("http://example.com/").value();
    auto res = fetcher.fetch(uri);
    REQUIRE(res.is_err());
    CHECK(res.error().kind == NetErrorKind::TorProxyUnavailable);

    // 2. .onion requested without any PrivacyManager -> OnionRequiresTor
    Fetcher bare_fetcher(fast_opts, nullptr);
    const auto onion_uri = parse_uri(std::string("http://") + kOnionHost + "/").value();
    auto onion_res = bare_fetcher.fetch(onion_uri);
    REQUIRE(onion_res.is_err());
    CHECK(onion_res.error().kind == NetErrorKind::OnionRequiresTor);
}

TEST_CASE("Fetcher blocks cross-boundary .onion <-> clearnet redirects, HTTP->Gemini redirects, and trackers") {
    CurlGlobalGuard curl_guard;
    xanadu::test_support::MockSocks5Server socks;
    REQUIRE(socks.port() != 0);

    socks.set_response_for_host(
        kOnionHost,
        "HTTP/1.1 302 Found\r\n"
        "Location: https://clearnet-leak.example/track\r\n"
        "Connection: close\r\n"
        "Content-Length: 0\r\n\r\n");

    socks.set_response_for_host(
        "clearnet-source.example",
        "HTTP/1.1 302 Found\r\n"
        "Location: http://" + std::string(kOnionHost) + "/hidden\r\n"
        "Connection: close\r\n"
        "Content-Length: 0\r\n\r\n");

    socks.set_response_for_host(
        "to-gemini.example",
        "HTTP/1.1 302 Found\r\n"
        "Location: gemini://capsule.example/\r\n"
        "Connection: close\r\n"
        "Content-Length: 0\r\n\r\n");

    TorPolicyConfig policy_cfg;
    policy_cfg.mode = RoutingMode::TorOnly;
    policy_cfg.tor_proxy = Socks5hEndpoint::parse(socks.socks5h_url()).value();
    auto pm = std::make_shared<PrivacyManager>(policy_cfg, TorControlConfig{}, true);

    Fetcher fetcher(FetchOptions{}, pm);

    // 1. .onion -> clearnet redirect MUST be blocked
    const auto onion_uri = parse_uri(std::string("http://") + kOnionHost + "/").value();
    auto r1 = fetcher.fetch(onion_uri);
    REQUIRE(r1.is_err());
    CHECK(r1.error().kind == NetErrorKind::CrossBoundaryRedirectBlocked);

    // 2. clearnet -> .onion redirect MUST be blocked
    const auto clear_uri = parse_uri("http://clearnet-source.example/").value();
    auto r2 = fetcher.fetch(clear_uri);
    REQUIRE(r2.is_err());
    CHECK(r2.error().kind == NetErrorKind::CrossBoundaryRedirectBlocked);

    // 3. HTTP -> Gemini cross-scheme redirect MUST require manual navigation
    const auto to_gem_uri = parse_uri("http://to-gemini.example/").value();
    auto r_gem = fetcher.fetch(to_gem_uri);
    REQUIRE(r_gem.is_err());
    CHECK(r_gem.error().kind == NetErrorKind::InvalidUri);

    // 4. Tracker domain blocked before any SOCKS5 connection is opened
    const std::size_t before = socks.recorded_requests().size();
    const auto tracker_uri = parse_uri("https://ads.doubleclick.net/pixel").value();
    auto r3 = fetcher.fetch(tracker_uri);
    REQUIRE(r3.is_err());
    CHECK(r3.error().kind == NetErrorKind::TrackerBlocked);
    CHECK(socks.recorded_requests().size() == before);
}

TEST_CASE("Opt-in live Tor network smoke test (XANADU_RUN_TOR_TESTS=1)") {
    if (std::getenv("XANADU_RUN_TOR_TESTS") == nullptr) {
        return;
    }
    CurlGlobalGuard curl_guard;
    TorPolicyConfig policy_cfg;
    policy_cfg.mode = RoutingMode::TorOnly;
    policy_cfg.tor_proxy = Socks5hEndpoint::parse("socks5h://127.0.0.1:9050").value();
    auto pm = std::make_shared<PrivacyManager>(policy_cfg, TorControlConfig{}, true);

    Fetcher fetcher(FetchOptions{}, pm);
    const auto uri = parse_uri("https://check.torproject.org/api/ip").value();
    auto res = fetcher.fetch(uri);
    REQUIRE(res.is_ok());
    const std::string body(res.value().raw_bytes.begin(), res.value().raw_bytes.end());
    CHECK(body.find("\"IsTor\":true") != std::string::npos);
}
