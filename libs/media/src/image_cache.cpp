#include <xanadu/media/image_cache.hpp>

#include <cctype>
#include <cstring>
#include <limits>
#include <list>
#include <mutex>
#include <unordered_map>

namespace xanadu::media {

namespace detail {
bool stb_probe_info(const std::uint8_t* data, int len, int* out_w, int* out_h, int* out_comp) noexcept;
std::uint8_t* stb_decode_rgba(const std::uint8_t* data, int len, int* out_w, int* out_h) noexcept;
void stb_free_pixels(std::uint8_t* pixels) noexcept;
} // namespace detail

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

std::string make_partition_key(
    const privacy::IsolationContext& ctx,
    std::string_view canonical_uri) {
    const std::string domain = normalize_domain(ctx.first_party_domain);
    std::string key;
    key.reserve(32 + domain.size() + canonical_uri.size());
    key += "p:";
    key += std::to_string(ctx.tab_id);
    key.push_back('|');
    key += domain;
    key.push_back('|');
    key.append(canonical_uri.data(), canonical_uri.size());
    return key;
}

} // namespace

Result<DecodedImage, MediaError> decode_image_bytes(
    std::span<const std::uint8_t> encoded_bytes,
    const ImageDecodeLimits& limits) {
    if (encoded_bytes.empty()) {
        return make_err(MediaError::EmptyInput);
    }
    if (encoded_bytes.size() > limits.max_encoded_bytes ||
        encoded_bytes.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        return make_err(MediaError::EncodedTooLarge);
    }

    const int len = static_cast<int>(encoded_bytes.size());
    int w = 0;
    int h = 0;
    int comp = 0;
    // Stage 1: Probe header dimensions BEFORE allocating pixel memory (Image-Bomb Defense)
    if (!detail::stb_probe_info(encoded_bytes.data(), len, &w, &h, &comp)) {
        return make_err(MediaError::DecodeFailed);
    }
    if (w <= 0 || h <= 0 || w > limits.max_width || h > limits.max_height) {
        return make_err(MediaError::ImageBombRejected);
    }
    const std::uint64_t decoded_bytes =
        static_cast<std::uint64_t>(w) * static_cast<std::uint64_t>(h) * 4ULL;
    if (decoded_bytes == 0 || decoded_bytes > limits.max_decoded_bytes) {
        return make_err(MediaError::ImageBombRejected);
    }

    // Stage 2: Full RGBA8 decode
    int dec_w = 0;
    int dec_h = 0;
    std::uint8_t* raw = detail::stb_decode_rgba(encoded_bytes.data(), len, &dec_w, &dec_h);
    if (raw == nullptr || dec_w <= 0 || dec_h <= 0) {
        detail::stb_free_pixels(raw);
        return make_err(MediaError::DecodeFailed);
    }

    const std::uint64_t actual_bytes =
        static_cast<std::uint64_t>(dec_w) * static_cast<std::uint64_t>(dec_h) * 4ULL;
    if (dec_w > limits.max_width || dec_h > limits.max_height || actual_bytes > limits.max_decoded_bytes) {
        detail::stb_free_pixels(raw);
        return make_err(MediaError::ImageBombRejected);
    }

    DecodedImage img;
    img.width = dec_w;
    img.height = dec_h;
    img.rgba_pixels.resize(static_cast<std::size_t>(actual_bytes));
    std::memcpy(img.rgba_pixels.data(), raw, img.rgba_pixels.size());
    detail::stb_free_pixels(raw);
    return img;
}

struct ImageCache::Impl {
    struct Entry {
        std::string cache_key;
        std::string canonical_uri;
        std::shared_ptr<const DecodedImage> image;
    };

    mutable std::mutex mutex;
    std::size_t max_bytes{64 * 1024 * 1024};
    std::size_t current_bytes{0};
    std::uint64_t next_generation{1};
    ImageDecodeLimits decode_limits;

    std::list<Entry> lru_list; // Front = MRU, Back = LRU
    std::unordered_map<std::string, std::list<Entry>::iterator> index;

    Impl(std::size_t max_b, ImageDecodeLimits lim)
        : max_bytes(max_b), decode_limits(lim) {}

    void evict_to_fit_locked(std::size_t incoming_bytes) {
        while (!lru_list.empty() && (current_bytes + incoming_bytes > max_bytes)) {
            const auto& back = lru_list.back();
            current_bytes -= back.image->byte_size();
            index.erase(back.cache_key);
            lru_list.pop_back();
        }
    }

    std::shared_ptr<const DecodedImage> put_locked(
        std::string cache_key,
        std::string canonical_uri,
        DecodedImage image) {
        image.generation = next_generation++;
        auto shared = std::make_shared<const DecodedImage>(std::move(image));

        if (auto it = index.find(cache_key); it != index.end()) {
            current_bytes -= it->second->image->byte_size();
            lru_list.erase(it->second);
            index.erase(it);
        }

        if (shared->byte_size() > max_bytes) {
            // Larger than entire cache budget: still return decoded image to caller, do not pin in LRU.
            return shared;
        }

        evict_to_fit_locked(shared->byte_size());
        lru_list.push_front(Entry{cache_key, std::move(canonical_uri), shared});
        index.emplace(std::move(cache_key), lru_list.begin());
        current_bytes += shared->byte_size();
        return shared;
    }
};

ImageCache::ImageCache(std::size_t max_cache_bytes, ImageDecodeLimits decode_limits)
    : impl_(std::make_unique<Impl>(max_cache_bytes, decode_limits)) {}

ImageCache::~ImageCache() = default;

std::shared_ptr<const DecodedImage> ImageCache::put(std::string canonical_uri, DecodedImage image) {
    std::lock_guard lock(impl_->mutex);
    std::string key = canonical_uri;
    return impl_->put_locked(std::move(key), std::move(canonical_uri), std::move(image));
}

std::shared_ptr<const DecodedImage> ImageCache::get(std::string_view canonical_uri) {
    std::lock_guard lock(impl_->mutex);
    const std::string key(canonical_uri);
    if (auto it = impl_->index.find(key); it != impl_->index.end()) {
        impl_->lru_list.splice(impl_->lru_list.begin(), impl_->lru_list, it->second);
        return it->second->image;
    }
    // Presentation fallback: allow UI renderer to display most-recent partitioned entry for this URI.
    for (auto it = impl_->lru_list.begin(); it != impl_->lru_list.end(); ++it) {
        if (it->canonical_uri == canonical_uri) {
            impl_->lru_list.splice(impl_->lru_list.begin(), impl_->lru_list, it);
            return it->image;
        }
    }
    return nullptr;
}

std::shared_ptr<const DecodedImage> ImageCache::get(
    std::string_view canonical_uri,
    const privacy::IsolationContext& isolation_ctx) {
    std::lock_guard lock(impl_->mutex);
    const std::string part_key = make_partition_key(isolation_ctx, canonical_uri);
    auto it = impl_->index.find(part_key);
    if (it == impl_->index.end()) {
        return nullptr;
    }
    impl_->lru_list.splice(impl_->lru_list.begin(), impl_->lru_list, it->second);
    return it->second->image;
}

std::optional<ImageDimensions> ImageCache::dimensions_of(std::string_view canonical_uri) const {
    std::lock_guard lock(impl_->mutex);
    const std::string key(canonical_uri);
    if (auto it = impl_->index.find(key); it != impl_->index.end()) {
        return it->second->image->dimensions();
    }
    for (const auto& entry : impl_->lru_list) {
        if (entry.canonical_uri == canonical_uri) {
            return entry.image->dimensions();
        }
    }
    return std::nullopt;
}

std::optional<ImageDimensions> ImageCache::dimensions_of(
    std::string_view canonical_uri,
    const privacy::IsolationContext& isolation_ctx) const {
    std::lock_guard lock(impl_->mutex);
    const std::string part_key = make_partition_key(isolation_ctx, canonical_uri);
    auto it = impl_->index.find(part_key);
    if (it == impl_->index.end()) {
        return std::nullopt;
    }
    return it->second->image->dimensions();
}

Result<std::shared_ptr<const DecodedImage>, MediaError> ImageCache::fetch_and_cache(
    const net::ParsedUri& uri,
    net::Fetcher& fetcher,
    const privacy::IsolationContext& isolation_ctx,
    bool user_opted_in_tor_persistence,
    std::stop_token stop_token) {

    const std::string canonical_key = uri.canonical_str(false);
    // Strict cache partitioning: only reuse entries fetched within the exact same
    // (tab_id, first_party_domain) isolation context.
    if (auto cached = get(canonical_key, isolation_ctx); cached != nullptr) {
        return cached;
    }

    net::FetchOptions opts;
    opts.reject_binary_content = false; // Allow PNG/JPEG/GIF/BMP bytes
    opts.max_body_bytes = impl_->decode_limits.max_encoded_bytes;
    opts.isolation = isolation_ctx;
    opts.user_opted_in_tor_persistence = user_opted_in_tor_persistence;

    auto fetch_res = fetcher.fetch(uri, stop_token, opts);
    if (fetch_res.is_err()) {
        if (fetch_res.error().kind == net::NetErrorKind::TrackerBlocked) {
            return make_err(MediaError::TrackerBlocked);
        }
        return make_err(MediaError::FetchFailed);
    }

    const auto& resp = fetch_res.value();
    auto dec_res = decode_image_bytes(resp.raw_bytes, impl_->decode_limits);
    if (dec_res.is_err()) {
        return make_err(dec_res.error());
    }

    privacy::DocumentPrivacyContext priv_ctx;
    priv_ctx.canonical_uri = resp.final_uri.canonical_str(false);
    priv_ctx.host = resp.final_uri.host;
    priv_ctx.routed_via_tor = resp.routed_via_tor;
    priv_ctx.ephemeral_tor_session = resp.routed_via_tor || privacy::is_onion_host(resp.final_uri.host);
    priv_ctx.user_opted_in_tor_persistence = user_opted_in_tor_persistence;

    auto img = std::move(dec_res.value());
    img.ephemeral_tor = !privacy::PersistenceGuard::allow_disk_write(priv_ctx);

    const std::string part_key = make_partition_key(isolation_ctx, canonical_key);
    std::lock_guard lock(impl_->mutex);
    return impl_->put_locked(part_key, canonical_key, std::move(img));
}

void ImageCache::purge_ephemeral() noexcept {
    std::lock_guard lock(impl_->mutex);
    for (auto it = impl_->lru_list.begin(); it != impl_->lru_list.end();) {
        if (it->image->ephemeral_tor) {
            impl_->current_bytes -= it->image->byte_size();
            impl_->index.erase(it->cache_key);
            it = impl_->lru_list.erase(it);
        } else {
            ++it;
        }
    }
}

void ImageCache::clear() noexcept {
    std::lock_guard lock(impl_->mutex);
    impl_->lru_list.clear();
    impl_->index.clear();
    impl_->current_bytes = 0;
}

std::size_t ImageCache::total_bytes() const noexcept {
    std::lock_guard lock(impl_->mutex);
    return impl_->current_bytes;
}

std::size_t ImageCache::entry_count() const noexcept {
    std::lock_guard lock(impl_->mutex);
    return impl_->index.size();
}

} // namespace xanadu::media
