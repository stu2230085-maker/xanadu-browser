#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <xanadu/foundation/base64.hpp>
#include <xanadu/foundation/config.hpp>
#include <xanadu/foundation/crypto_sha256.hpp>
#include <xanadu/foundation/event_bus.hpp>
#include <xanadu/foundation/result.hpp>
#include <xanadu/foundation/utf8.hpp>

#include <array>
#include <filesystem>
#include <string>

using namespace xanadu::foundation;

TEST_CASE("SHA-256 and HMAC-SHA256 pass RFC 6234 / RFC 4231 test vectors") {
    SUBCASE("SHA-256 of empty string and 'abc'") {
        CHECK(crypto::to_hex_lower(crypto::sha256("")) ==
              "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
        CHECK(crypto::to_hex_lower(crypto::sha256("abc")) ==
              "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    }

    SUBCASE("HMAC-SHA256 RFC 4231 Test Case 2 (key='Jefe', data='what do ya want for nothing?')") {
        const std::string data = "what do ya want for nothing?";
        const auto mac = crypto::hmac_sha256(
            "Jefe",
            std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(data.data()), data.size()));
        CHECK(crypto::to_hex_lower(mac) ==
              "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
    }

    SUBCASE("Hex round-trip, constant_time_equal, and CSPRNG") {
        std::array<std::uint8_t, 32> rnd{};
        REQUIRE(crypto::secure_random_bytes(rnd));
        const std::string hex = crypto::to_hex_upper(rnd);
        CHECK(hex.size() == 64);
        auto decoded = crypto::from_hex(hex);
        REQUIRE(decoded.has_value());
        CHECK(crypto::constant_time_equal(rnd, *decoded));

        (*decoded)[0] ^= 0x01U;
        CHECK_FALSE(crypto::constant_time_equal(rnd, *decoded));
    }
}

TEST_CASE("Foundation UTF-8 helpers, ConfigStore, and EventBus") {
    CHECK(utf8::is_valid("こんにちは🌐"));
    CHECK_FALSE(utf8::is_codepoint_boundary("あ", 1));

    ConfigStore cfg;
    cfg.set("tor.socks_endpoint", "socks5h://127.0.0.1:9050");
    cfg.set_bool("tor.persist_history", false);
    cfg.set_int("js.timer_granularity_ms", 100);

    const auto tmp = std::filesystem::temp_directory_path() / "xanadu_test_foundation.conf";
    REQUIRE(cfg.save_to_file(tmp));

    ConfigStore loaded;
    REQUIRE(loaded.load_from_file(tmp));
    CHECK(loaded.get_string("tor.socks_endpoint") == "socks5h://127.0.0.1:9050");
    CHECK_FALSE(loaded.get_bool("tor.persist_history", true));
    CHECK(loaded.get_int("js.timer_granularity_ms") == 100);
    std::error_code ec;
    std::filesystem::remove(tmp, ec);

    struct PingEvent { int value; };
    EventBus bus;
    int received = 0;
    const auto sub = bus.subscribe<PingEvent>([&](const PingEvent& ev) { received += ev.value; });
    bus.publish(PingEvent{42});
    CHECK(received == 42);
    bus.unsubscribe(sub);
    bus.publish(PingEvent{10});
    CHECK(received == 42);
}

TEST_CASE("Base64 RFC 4648 round-trip and X.509 PEM-to-DER SHA-256 extraction") {
    const std::string raw = "Xanadu Gemini TOFU cert payload!";
    const std::span<const std::uint8_t> raw_bytes(
        reinterpret_cast<const std::uint8_t*>(raw.data()), raw.size());
    const std::string b64 = xanadu::foundation::base64_encode(raw_bytes);
    const auto decoded = xanadu::foundation::base64_decode(b64);
    REQUIRE(decoded.has_value());
    CHECK(std::string(decoded->begin(), decoded->end()) == raw);

    CHECK_FALSE(xanadu::foundation::base64_decode("!!!invalid").has_value());

    const std::string pem =
        "Cert:-----BEGIN CERTIFICATE-----\n" + b64 + "\n-----END CERTIFICATE-----\n";
    const auto der = xanadu::foundation::extract_pem_certificate_der(pem);
    REQUIRE(der.has_value());
    CHECK(*der == std::vector<std::uint8_t>(raw_bytes.begin(), raw_bytes.end()));
    const auto fp = xanadu::foundation::crypto::to_hex_lower(
        xanadu::foundation::crypto::sha256(*der));
    CHECK(fp.size() == 64);
}

