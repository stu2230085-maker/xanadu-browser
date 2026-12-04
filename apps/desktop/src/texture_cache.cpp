#include "texture_cache.hpp"

#include <cstdint>

namespace xanadu::ui {

TextureCache::~TextureCache() {
    clear();
}

void TextureCache::set_renderer(SDL_Renderer* renderer) noexcept {
    if (renderer_ != renderer) {
        clear();
        renderer_ = renderer;
    }
}

ImTextureID TextureCache::get_or_upload(
    std::string_view canonical_uri,
    const media::DecodedImage& decoded) {
    if (renderer_ == nullptr || decoded.width <= 0 || decoded.height <= 0 || decoded.rgba_pixels.empty()) {
        return ImTextureID_Invalid;
    }

    const std::string key(canonical_uri);
    if (auto it = textures_.find(key); it != textures_.end()) {
        if (it->second.texture != nullptr && it->second.generation == decoded.generation) {
            return static_cast<ImTextureID>(reinterpret_cast<std::uintptr_t>(it->second.texture));
        }
        if (it->second.texture != nullptr) {
            SDL_DestroyTexture(it->second.texture);
        }
        textures_.erase(it);
    }

    SDL_Texture* tex = SDL_CreateTexture(
        renderer_,
        SDL_PIXELFORMAT_RGBA32,
        SDL_TEXTUREACCESS_STATIC,
        decoded.width,
        decoded.height);
    if (tex == nullptr) {
        return ImTextureID_Invalid;
    }

    const int pitch = decoded.width * 4;
    if (!SDL_UpdateTexture(tex, nullptr, decoded.rgba_pixels.data(), pitch)) {
        SDL_DestroyTexture(tex);
        return ImTextureID_Invalid;
    }
    SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);

    textures_.emplace(key, GpuEntry{tex, decoded.generation, decoded.ephemeral_tor});
    return static_cast<ImTextureID>(reinterpret_cast<std::uintptr_t>(tex));
}

void TextureCache::purge_ephemeral() noexcept {
    for (auto it = textures_.begin(); it != textures_.end(); ) {
        if (it->second.ephemeral_tor) {
            if (it->second.texture != nullptr) {
                SDL_DestroyTexture(it->second.texture);
            }
            it = textures_.erase(it);
        } else {
            ++it;
        }
    }
}

void TextureCache::clear() noexcept {
    for (auto& [_, entry] : textures_) {
        if (entry.texture != nullptr) {
            SDL_DestroyTexture(entry.texture);
        }
    }
    textures_.clear();
}

} // namespace xanadu::ui
