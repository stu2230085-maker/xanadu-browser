#pragma once

#include <xanadu/media/image_cache.hpp>

#include <SDL3/SDL.h>
#include <imgui.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>

namespace xanadu::ui {

// GPU-side SDL_Texture cache isolated strictly inside apps/desktop (never in libs/).
// Uploads DecodedImage RGBA8 buffers on demand and mirrors ImageCache's ephemeral Tor purge.
class TextureCache {
public:
    TextureCache() = default;
    ~TextureCache();

    TextureCache(const TextureCache&) = delete;
    TextureCache& operator=(const TextureCache&) = delete;

    void set_renderer(SDL_Renderer* renderer) noexcept;
    [[nodiscard]] ImTextureID get_or_upload(
        std::string_view canonical_uri,
        const media::DecodedImage& decoded);

    void purge_ephemeral() noexcept;
    void clear() noexcept;

private:
    struct GpuEntry {
        SDL_Texture* texture{nullptr};
        std::uint64_t generation{0};
        bool ephemeral_tor{false};
    };

    SDL_Renderer* renderer_{nullptr};
    std::unordered_map<std::string, GpuEntry> textures_;
};

} // namespace xanadu::ui
