#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <xanadu/net/gemini_transport.hpp>
#include <xanadu/net/tofu_store.hpp>
#include <xanadu/net/uri.hpp>
#include <xanadu/privacy/privacy_manager.hpp>

#include <atomic>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

using namespace xanadu::net;
using namespace xanadu::privacy;

namespace {

constexpr const char* kOnionGeminiHost =
    "gemi64v3oniontestexampleaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa.onion";

struct MockScript {
    GeminiPeerCert cert;
    std::string raw_response;
};

struct MockHarness {
    std::unordered_map<std::string, MockScript> scripts;
    std::vector<GeminiConnectConfig> connects;
    std::vector<std::string> sent_payloads;
};

class MockGeminiTransport final : public IGeminiTransport {
public:
    explicit MockGeminiTransport(std::shared_ptr<MockHarness> harness)
        : harness_(std::move(harness)) {}

    xanadu::Result<GeminiPeerCert, NetError> connect_tls(
        const GeminiConnectConfig& cfg,
        std::stop_token) override {
        harness_->connects.push_back(cfg);
        auto it = harness_->scripts.find(cfg.host);
        if (it == harness_->scripts.end()) {
            return xanadu::make_err(NetError{NetErrorKind::ConnectionFailed, "No mock script for host", 0, std::nullopt});
        }
        active_response_ = it->second.raw_response;
        return it->second.cert;
    }

    xanadu::Result<std::monostate, NetError> send_all(
        std::string_view payload,
        std::uint32_t,
        std::stop_token) override {
        harness_->sent_payloads.emplace_back(payload);
        return std::monostate{};
    }

    xanadu::Result<std::vector<std::uint8_t>, NetError> recv_all(
        std::size_t max_bytes,
        std::uint32_t,
        std::stop_token) override {
        if (active_response_.size() > max_bytes) {
            return xanadu::make_err(NetError{NetErrorKind::ResponseTooLarge, "Too large", 0, std::nullopt});
        }
        return std::vector<std::uint8_t>(active_response_.begin(), active_response_.end());
    }

    void close() noexcept override {}

private:
    std::shared_ptr<MockHarness> harness_;
    std::string active_response_;
};

} // namespace

TEST_CASE("Gemini URI parsing and default port 1965 normalization") {
    auto u = parse_uri("gemini://geminiprotocol.net/docs/faq.gmi");
    REQUIRE(u.is_ok());
    CHECK(u.value().scheme == Scheme::Gemini);
    CHECK(u.value().host == "geminiprotocol.net");
    CHECK(u.value().port == 1965);
    CHECK(u.value().canonical_str() == "gemini://geminiprotocol.net/docs/faq.gmi");

    auto rel = resolve_uri(u.value(), "../spec.gmi");
    REQUIRE(rel.is_ok());
    CHECK(rel.value().canonical_str() == "gemini://geminiprotocol.net/spec.gmi");
}

TEST_CASE("GeminiClient enforces pre-send TOFU pinning, mismatch abort, and explicit trust recovery") {
    auto tofu = std::make_shared<TofuCertStore>(TofuCertStore::open(":memory:").value());
    auto pm = std::make_shared<PrivacyManager>();
    auto harness = std::make_shared<MockHarness>();

    harness->scripts["capsule.example"] = MockScript{
        GeminiPeerCert{"1111111111111111111111111111111111111111111111111111111111111111", "CN=capsule.example", "2027-01-01"},
        "20 text/gemini; charset=utf-8\r\n# Welcome to Gemini\n=> /next Next Page\n"
    };

    GeminiClient client(pm, tofu, [harness]() { return std::make_unique<MockGeminiTransport>(harness); });
    const auto uri = parse_uri("gemini://capsule.example/").value();

    // 1. First use: pinned to SQLite and succeeds
    auto r1 = client.fetch(uri);
    REQUIRE(r1.is_ok());
    CHECK(r1.value().status_code == 20);
    CHECK(r1.value().mime_type == "text/gemini");
    CHECK(r1.value().header_charset == "utf-8");
    CHECK(tofu->persisted_pin_count() == 1);
    REQUIRE(harness->sent_payloads.size() == 1);
    CHECK(harness->sent_payloads[0] == "gemini://capsule.example/\r\n");

    // 2. Certificate rotates unexpectedly -> MUST abort BEFORE sending URI!
    harness->scripts["capsule.example"].cert.fingerprint_sha256 =
        "2222222222222222222222222222222222222222222222222222222222222222";
    auto r2 = client.fetch(uri);
    REQUIRE(r2.is_err());
    CHECK(r2.error().kind == NetErrorKind::GeminiTofuMismatch);
    REQUIRE(r2.error().tofu_mismatch.has_value());
    CHECK(r2.error().tofu_mismatch->status == TofuStatus::Mismatch);
    CHECK(r2.error().tofu_mismatch->expected->fingerprint_sha256 ==
          "1111111111111111111111111111111111111111111111111111111111111111");
    CHECK(r2.error().tofu_mismatch->observed.fingerprint_sha256 ==
          "2222222222222222222222222222222222222222222222222222222222222222");
    // CRITICAL: sent_payloads count MUST still be 1 (zero bytes sent to unverified peer!)
    CHECK(harness->sent_payloads.size() == 1);

    // 3. User explicitly trusts new certificate -> subsequent fetch succeeds
    DocumentPrivacyContext clear_ctx{uri.canonical_str(), "capsule.example"};
    REQUIRE(tofu->trust_new_fingerprint(r2.error().tofu_mismatch->observed, clear_ctx).is_ok());
    auto r3 = client.fetch(uri);
    REQUIRE(r3.is_ok());
    CHECK(harness->sent_payloads.size() == 2);
}

TEST_CASE("GeminiClient handles statuses 10, 11, 30, 51, 60 and blocks cross-boundary redirects") {
    auto tofu = std::make_shared<TofuCertStore>(TofuCertStore::open(":memory:").value());
    TorPolicyConfig policy_cfg;
    policy_cfg.mode = RoutingMode::AutoOnion;
    auto pm = std::make_shared<PrivacyManager>(policy_cfg);
    auto harness = std::make_shared<MockHarness>();

    const GeminiPeerCert ok_cert{"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", "CN=test", "2028-01-01"};
    harness->scripts["input.example"] = {ok_cert, "11 Enter secret passphrase\r\n"};
    harness->scripts["redir.example"] = {ok_cert, "31 gemini://dest.example/final\r\n"};
    harness->scripts["dest.example"] = {ok_cert, "20 text/gemini\r\n# Final Destination\n"};
    harness->scripts["notfound.example"] = {ok_cert, "51 Page not found\r\n"};
    harness->scripts["certreq.example"] = {ok_cert, "60 Client certificate required\r\n"};
    harness->scripts["leak.example"] = {ok_cert, std::string("30 gemini://") + kOnionGeminiHost + "/hidden\r\n"};

    GeminiClient client(pm, tofu, [harness]() { return std::make_unique<MockGeminiTransport>(harness); });

    // Status 11 sensitive input
    auto s11 = client.fetch(parse_uri("gemini://input.example/login").value());
    REQUIRE(s11.is_ok());
    CHECK(s11.value().status_code == 11);
    CHECK(s11.value().mime_type == "application/x-gemini-input");
    CHECK(s11.value().gemini_meta == "Enter secret passphrase");

    // Status 31 redirect followed cleanly
    auto s31 = client.fetch(parse_uri("gemini://redir.example/old").value());
    REQUIRE(s31.is_ok());
    CHECK(s31.value().final_uri.canonical_str() == "gemini://dest.example/final");

    // Status 51 permanent failure
    auto s51 = client.fetch(parse_uri("gemini://notfound.example/missing").value());
    REQUIRE(s51.is_err());
    CHECK(s51.error().kind == NetErrorKind::HttpError);
    CHECK(s51.error().os_or_curl_code == 51);

    // Status 60 client cert required
    auto s60 = client.fetch(parse_uri("gemini://certreq.example/private").value());
    REQUIRE(s60.is_err());
    CHECK(s60.error().kind == NetErrorKind::GeminiClientCertRequired);

    // Clearnet -> .onion redirect blocked!
    auto leak = client.fetch(parse_uri("gemini://leak.example/").value());
    REQUIRE(leak.is_err());
    CHECK(leak.error().kind == NetErrorKind::CrossBoundaryRedirectBlocked);
}

TEST_CASE("GeminiClient routes .onion capsules over socks5h:// with RAM-only TOFU and Fail-Closed") {
    auto tofu = std::make_shared<TofuCertStore>(TofuCertStore::open(":memory:").value());
    auto harness = std::make_shared<MockHarness>();
    harness->scripts[kOnionGeminiHost] = MockScript{
        GeminiPeerCert{"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb", "CN=onion", "2028-01-01"},
        "20 text/gemini\r\n# Hidden Gemini Capsule\n"
    };

    // 1. AutoOnion -> routes through socks5h:// with IsolateSOCKSAuth, TOFU stays strictly in RAM!
    TorPolicyConfig auto_cfg;
    auto_cfg.mode = RoutingMode::AutoOnion;
    auto pm = std::make_shared<PrivacyManager>(auto_cfg);
    GeminiClient client(pm, tofu, [harness]() { return std::make_unique<MockGeminiTransport>(harness); });

    const auto onion_uri = parse_uri(std::string("gemini://") + kOnionGeminiHost + "/").value();
    FetchOptions opts;
    opts.isolation = {7, kOnionGeminiHost};
    auto ok = client.fetch(onion_uri, opts);
    REQUIRE(ok.is_ok());
    CHECK(ok.value().routed_via_tor);
    REQUIRE(harness->connects.size() == 1);
    REQUIRE(harness->connects[0].proxy.has_value());
    CHECK(harness->connects[0].proxy->canonical_url() == "socks5h://127.0.0.1:9050");
    CHECK_FALSE(harness->connects[0].socks_username.empty());
    // CRITICAL PRIVACY CHECK: .onion host MUST NOT be persisted to SQLite tofu_certs!
    CHECK(tofu->persisted_pin_count() == 0);

    // 2. Direct mode -> .onion MUST fail closed with zero TLS connections opened!
    pm->set_routing_mode(RoutingMode::Direct);
    auto blocked = client.fetch(onion_uri, opts);
    REQUIRE(blocked.is_err());
    CHECK(blocked.error().kind == NetErrorKind::OnionRequiresTor);
    CHECK(harness->connects.size() == 1);
}
