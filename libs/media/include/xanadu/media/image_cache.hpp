#pragma once

#include <xanadu/foundation/result.hpp>
#include <xanadu/net/fetcher.hpp>
#include <xanadu/net/uri.hpp>
#include <xanadu/privacy/persistence_guard.hpp>
#include <xanadu/privacy/stream_isolation.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace xanadu::media {

enum class MediaError : std::uint8_t {
    EmptyInput,
    EncodedTooLarge,
    ImageBombRejected,
    DecodeFailed,
    TrackerBlocked,
    FetchFailed
};

struct ImageDecodeLimits {
    std::size_t max_encoded_bytes{8 * 1024 * 1024};   // 8 MiB encoded input cap
    int max_width{4096};
    int max_height{4096};
    std::size_t max_decoded_bytes{32 * 1024 * 1024};  // 32 MiB RGBA8 decoded cap per image
};

struct ImageDimensions {
    int width{0};
    int height{0};
};

struct DecodedImage {
    int width{0};
    int height{0};
    std::vector<std::uint8_t> rgba_pixels; // 4 bytes per pixel (R, G, B, A)
    bool ephemeral_tor{false};
    std::uint64_t generation{1};

    [[nodiscard]] std::size_t byte_size() const noexcept { return rgba_pixels.size(); }
    [[nodiscard]] ImageDimensions dimensions() const noexcept { return {width, height}; }
};

// Two-stage memory-only image decoder (PNG/JPEG/GIF/BMP) with header-first image-bomb protection.
[[nodiscard]] Result<DecodedImage, MediaError> decode_image_bytes(
    std::span<const std::uint8_t> encoded_bytes,
    const ImageDecodeLimits& limits = {});

// Pure RAM-only bounded LRU decoded image cache (zero disk writes).
// Remote fetches MUST go through net::Fetcher + PrivacyManager (TrackerBlocker + Tor socks5h://)
// and are partitioned by (tab_id, first_party_domain) to prevent cross-site cache tracking.
class ImageCache {
public:
    explicit ImageCache(
        std::size_t max_cache_bytes = 64 * 1024 * 1024,
        ImageDecodeLimits decode_limits = {});
    ~ImageCache();

    ImageCache(const ImageCache&) = delete;
    ImageCache& operator=(const ImageCache&) = delete;

    std::shared_ptr<const DecodedImage> put(std::string canonical_uri, DecodedImage image);
    [[nodiscard]] std::shared_ptr<const DecodedImage> get(std::string_view canonical_uri);
    [[nodiscard]] std::shared_ptr<const DecodedImage> get(
        std::string_view canonical_uri,
        const privacy::IsolationContext& isolation_ctx);
    [[nodiscard]] std::optional<ImageDimensions> dimensions_of(std::string_view canonical_uri) const;
    [[nodiscard]] std::optional<ImageDimensions> dimensions_of(
        std::string_view canonical_uri,
        const privacy::IsolationContext& isolation_ctx) const;

    [[nodiscard]] Result<std::shared_ptr<const DecodedImage>, MediaError> fetch_and_cache(
        const net::ParsedUri& uri,
        net::Fetcher& fetcher,
        const privacy::IsolationContext& isolation_ctx,
        bool user_opted_in_tor_persistence = false,
        std::stop_token stop_token = {});

    void purge_ephemeral() noexcept;
    void clear() noexcept;

    [[nodiscard]] std::size_t total_bytes() const noexcept;
    [[nodiscard]] std::size_t entry_count() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace xanadu::media
