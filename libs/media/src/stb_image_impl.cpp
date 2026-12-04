#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#include <cstdint>

namespace xanadu::media::detail {

bool stb_probe_info(const std::uint8_t* data, int len, int* out_w, int* out_h, int* out_comp) noexcept {
    return stbi_info_from_memory(data, len, out_w, out_h, out_comp) != 0;
}

std::uint8_t* stb_decode_rgba(const std::uint8_t* data, int len, int* out_w, int* out_h) noexcept {
    int comp = 0;
    return stbi_load_from_memory(data, len, out_w, out_h, &comp, 4);
}

void stb_free_pixels(std::uint8_t* pixels) noexcept {
    if (pixels != nullptr) {
        stbi_image_free(pixels);
    }
}

} // namespace xanadu::media::detail
