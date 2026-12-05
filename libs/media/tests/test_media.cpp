#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <xanadu/media/image_cache.hpp>
#include <xanadu/net/fetcher.hpp>
#include <xanadu/net/uri.hpp>
#include <xanadu/privacy/privacy_manager.hpp>
#include <xanadu/test_support/mock_socks5_server.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <cstring>
#include <vector>

using namespace xanadu::media;
using namespace xanadu::net;
using namespace xanadu::privacy;

namespace {

void append_be32(std::vector<std::uint8_t>& out, std::uint32_t v) {
    out.push_back(static_cast<std::uint8_t>((v >> 24) & 0xFF));
    out.push_back(static_cast<std::uint8_t>((v >> 16) & 0xFF));
    out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFF));
    out.push_back(static_cast<std::uint8_t>(v & 0xFF));
}

std::uint32_t crc32_ieee(const std::uint8_t* data, std::size_t len) {
    std::uint32_t crc = 0xFFFFFFFFu;
    for (std::size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b) {
            const std::uint32_t mask = static_cast<std::uint32_t>(-(static_cast<std::int32_t>(crc & 1u)));
            crc = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return ~crc;
}

std::uint32_t adler32(const std::vector<std::uint8_t>& data) {
    constexpr std::uint32_t kMod = 65521u;
    std::uint32_t s1 = 1u;
    std::uint32_t s2 = 0u;
    for (std::uint8_t b : data) {
        s1 = (s1 + b) % kMod;
        s2 = (s2 + s1) % kMod;
    }
    return (s2 << 16) | s1;
}

void append_png_chunk(std::vector<std::uint8_t>& out, const char type[4],
                      const std::vector<std::uint8_t>& payload) {
    append_be32(out, static_cast<std::uint32_t>(payload.size()));
    const std::size_t type_offset = out.size();
    out.insert(out.end(), type, type + 4);
    out.insert(out.end(), payload.begin(), payload.end());
    const std::uint32_t crc = crc32_ieee(out.data() + type_offset, 4 + payload.size());
    append_be32(out, crc);
}

// Synthesizes a valid uncompressed RGBA8 PNG of size w x h filled with solid (r, g, b, a).
std::vector<std::uint8_t> make_solid_png(std::uint32_t w, std::uint32_t h,
                                         std::uint8_t r, std::uint8_t g,
                                         std::uint8_t b, std::uint8_t a) {
    std::vector<std::uint8_t> png = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};

    std::vector<std::uint8_t> ihdr;
    append_be32(ihdr, w);
    append_be32(ihdr, h);
    ihdr.push_back(8); // bit depth
    ihdr.push_back(6); // color type RGBA
    ihdr.push_back(0); // compression
    ihdr.push_back(0); // filter
    ihdr.push_back(0); // interlace
    append_png_chunk(png, "IHDR", ihdr);

    // Raw filtered scanlines (filter=0 per row)
    std::vector<std::uint8_t> raw;
    raw.reserve(static_cast<std::size_t>(h) * (1 + static_cast<std::size_t>(w) * 4));
    for (std::uint32_t y = 0; y < h; ++y) {
        raw.push_back(0);
        for (std::uint32_t x = 0; x < w; ++x) {
            raw.push_back(r);
            raw.push_back(g);
            raw.push_back(b);
            raw.push_back(a);
        }
    }

    // Wrap raw scanlines in a single uncompressed zlib stored block (requires raw.size() <= 65535)
    std::vector<std::uint8_t> zlib;
    zlib.push_back(0x78);
    zlib.push_back(0x01);
    zlib.push_back(0x01); // BFINAL=1, BTYPE=00 (stored)
    const auto len = static_cast<std::uint16_t>(raw.size());
    const auto nlen = static_cast<std::uint16_t>(~len);
    zlib.push_back(static_cast<std::uint8_t>(len & 0xFF));
    zlib.push_back(static_cast<std::uint8_t>((len >> 8) & 0xFF));
    zlib.push_back(static_cast<std::uint8_t>(nlen & 0xFF));
    zlib.push_back(static_cast<std::uint8_t>((nlen >> 8) & 0xFF));
    zlib.insert(zlib.end(), raw.begin(), raw.end());
    append_be32(zlib, adler32(raw));
    append_png_chunk(png, "IDAT", zlib);
    append_png_chunk(png, "IEND", {});
    return png;
}

// Synthesizes a tiny PNG header claiming gigantic dimensions (image bomb).
std::vector<std::uint8_t> make_image_bomb_png(std::uint32_t fake_w, std::uint32_t fake_h) {
    std::vector<std::uint8_t> png = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    std::vector<std::uint8_t> ihdr;
    append_be32(ihdr, fake_w);
    append_be32(ihdr, fake_h);
    ihdr.push_back(8);
    ihdr.push_back(6);
    ihdr.push_back(0);
    ihdr.push_back(0);
    ihdr.push_back(0);
    append_png_chunk(png, "IHDR", ihdr);
    append_png_chunk(png, "IDAT", {0x78, 0x01});
    return png;
}

} // namespace

TEST_CASE("decode_image_bytes decodes valid RGBA PNG accurately") {
    const auto png = make_solid_png(4, 3, 0x12, 0x34, 0x56, 0xFE);
    const auto res = decode_image_bytes(png);
    REQUIRE(res.is_ok());
    const auto& img = res.value();
    CHECK(img.width == 4);
    CHECK(img.height == 3);
    REQUIRE(img.rgba_pixels.size() == 4 * 3 * 4);
    CHECK(img.rgba_pixels[0] == 0x12);
    CHECK(img.rgba_pixels[1] == 0x34);
    CHECK(img.rgba_pixels[2] == 0x56);
    CHECK(img.rgba_pixels[3] == 0xFE);
}

TEST_CASE("decode_image_bytes rejects image bombs, oversized inputs, empty and garbage data") {
    // 1. Empty input
    CHECK(decode_image_bytes({}).error() == MediaError::EmptyInput);

    // 2. Crafted tiny 8192x8192 PNG header (256 MiB decoded) -> rejected before pixel allocation
    const auto bomb = make_image_bomb_png(8192, 8192);
    const auto bomb_res = decode_image_bytes(bomb);
    REQUIRE(bomb_res.is_err());
    CHECK(bomb_res.error() == MediaError::ImageBombRejected);

    // 3. Valid PNG exceeding custom decoded byte budget
    const auto medium_png = make_solid_png(16, 16, 0xFF, 0x00, 0x00, 0xFF);
    ImageDecodeLimits tight_limits;
    tight_limits.max_decoded_bytes = 512; // 16*16*4 = 1024 > 512
    CHECK(decode_image_bytes(medium_png, tight_limits).error() == MediaError::ImageBombRejected);

    // 4. Encoded input larger than max_encoded_bytes
    ImageDecodeLimits encoded_limits;
    encoded_limits.max_encoded_bytes = 16;
    CHECK(decode_image_bytes(medium_png, encoded_limits).error() == MediaError::EncodedTooLarge);

    // 5. Corrupt/garbage bytes
    const std::array<std::uint8_t, 12> garbage = {'N', 'O', 'T', '_', 'A', 'N', '_', 'I', 'M', 'A', 'G', 'E'};
    CHECK(decode_image_bytes(garbage).error() == MediaError::DecodeFailed);
}

TEST_CASE("ImageCache enforces LRU byte budget and purges ephemeral Tor entries selectively") {
    // Each 4x4 RGBA image = 64 bytes; cache cap = 150 bytes -> max 2 images
    ImageCache cache(150);

    auto make_img = [](bool tor) {
        DecodedImage img;
        img.width = 4;
        img.height = 4;
        img.rgba_pixels.assign(64, 0xAA);
        img.ephemeral_tor = tor;
        return img;
    };

    cache.put("https://a.example/1.png", make_img(false));
    cache.put("https://b.example/2.png", make_img(true));
    CHECK(cache.entry_count() == 2);
    CHECK(cache.total_bytes() == 128);

    // Touch 'a' so 'b' becomes LRU
    REQUIRE(cache.get("https://a.example/1.png") != nullptr);

    // Insert 'c' -> should evict 'b' (LRU), keeping 'a' and 'c'
    cache.put("https://c.example/3.png", make_img(true));
    CHECK(cache.entry_count() == 2);
    CHECK(cache.get("https://b.example/2.png") == nullptr);
    CHECK(cache.get("https://a.example/1.png") != nullptr);
    CHECK(cache.get("https://c.example/3.png") != nullptr);

    // purge_ephemeral() wipes 'c' (ephemeral Tor) while retaining 'a' (clearnet)
    cache.purge_ephemeral();
    CHECK(cache.entry_count() == 1);
    CHECK(cache.get("https://a.example/1.png") != nullptr);
    CHECK(cache.get("https://c.example/3.png") == nullptr);
    REQUIRE(cache.dimensions_of("https://a.example/1.png").has_value());
    CHECK(cache.dimensions_of("https://a.example/1.png")->width == 4);
}

TEST_CASE("ImageCache::fetch_and_cache routes via Tor socks5h ATYP=0x03, partitions by isolation context, and blocks trackers") {
    CurlGlobalGuard curl_guard;
    xanadu::test_support::MockSocks5Server socks;
    REQUIRE(socks.port() != 0);

    constexpr const char* kOnionHost =
        "duckduckgogg42xjoc72x3sjasowoarfbgcmvfimaftt6twagswzczad.onion";

    const auto png = make_solid_png(2, 2, 0x00, 0xFF, 0x80, 0xFF);
    std::string raw_http =
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: image/png\r\n"
        "Content-Length: " + std::to_string(png.size()) + "\r\n"
        "Connection: close\r\n\r\n";
    raw_http.append(reinterpret_cast<const char*>(png.data()), png.size());
    socks.set_response_for_host(kOnionHost, raw_http);

    TorPolicyConfig policy_cfg;
    policy_cfg.mode = RoutingMode::AutoOnion;
    policy_cfg.tor_proxy = Socks5hEndpoint::parse(socks.socks5h_url()).value();
    auto pm = std::make_shared<PrivacyManager>(policy_cfg, TorControlConfig{}, true);

    Fetcher fetcher(FetchOptions{}, pm);
    ImageCache cache;

    // 1. Tracker image URL must be blocked BEFORE touching SOCKS5 proxy
    const auto tracker_uri = parse_uri("https://stats.doubleclick.net/pixel.png").value();
    const auto blocked_res = cache.fetch_and_cache(tracker_uri, fetcher, {1, "example.com"});
    REQUIRE(blocked_res.is_err());
    CHECK(blocked_res.error() == MediaError::TrackerBlocked);
    CHECK(socks.recorded_requests().empty());

    // 2. .onion image URL must route through socks5h with ATYP=0x03 and be marked ephemeral_tor
    const auto onion_uri = parse_uri(std::string("http://") + kOnionHost + "/logo.png").value();
    const IsolationContext tab7{7, kOnionHost};
    const IsolationContext tab8{8, "other-site.onion"};

    const auto onion_res = cache.fetch_and_cache(onion_uri, fetcher, tab7);
    REQUIRE(onion_res.is_ok());
    CHECK(onion_res.value()->width == 2);
    CHECK(onion_res.value()->height == 2);
    CHECK(onion_res.value()->ephemeral_tor);

    const auto recorded = socks.recorded_requests();
    REQUIRE(recorded.size() == 1);
    CHECK(recorded[0].atyp == 0x03);
    CHECK(recorded[0].target_host == kOnionHost);

    // 3. Second fetch in the SAME isolation context hits RAM cache (no extra SOCKS5 request)
    const auto cached_res = cache.fetch_and_cache(onion_uri, fetcher, tab7);
    REQUIRE(cached_res.is_ok());
    CHECK(socks.recorded_requests().size() == 1);

    // 4. Fetch of the same URI from a DIFFERENT tab/origin MUST NOT share tab7's cache!
    const auto tab8_res = cache.fetch_and_cache(onion_uri, fetcher, tab8);
    REQUIRE(tab8_res.is_ok());
    const auto after_tab8 = socks.recorded_requests();
    REQUIRE(after_tab8.size() == 2);
    CHECK(after_tab8[0].username != after_tab8[1].username);
    CHECK(cache.get(onion_uri.canonical_str(), tab7) != nullptr);
    CHECK(cache.get(onion_uri.canonical_str(), tab8) != nullptr);

    // 5. Ephemeral purge removes all partitioned .onion entries from RAM
    cache.purge_ephemeral();
    CHECK(cache.get(onion_uri.canonical_str()) == nullptr);
    CHECK(cache.get(onion_uri.canonical_str(), tab7) == nullptr);
    CHECK(cache.get(onion_uri.canonical_str(), tab8) == nullptr);
}
