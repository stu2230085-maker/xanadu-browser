#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace xanadu::foundation::utf8 {

enum class SnapDirection : std::uint8_t {
    Floor,
    Ceil,
    Nearest
};

[[nodiscard]] bool is_valid(std::string_view sv) noexcept;
[[nodiscard]] std::string sanitize(std::string_view sv);

[[nodiscard]] bool is_codepoint_boundary(std::string_view sv, std::size_t byte_offset) noexcept;
[[nodiscard]] char32_t decode_next(std::string_view sv, std::size_t& byte_offset) noexcept;

[[nodiscard]] std::size_t snap_to_codepoint_boundary(
    std::string_view sv, std::size_t byte_offset, SnapDirection dir = SnapDirection::Floor) noexcept;

[[nodiscard]] std::size_t snap_to_grapheme_boundary(
    std::string_view sv, std::size_t byte_offset, SnapDirection dir = SnapDirection::Floor) noexcept;

[[nodiscard]] std::size_t prev_grapheme_boundary(std::string_view sv, std::size_t byte_offset) noexcept;
[[nodiscard]] std::size_t next_grapheme_boundary(std::string_view sv, std::size_t byte_offset) noexcept;

} // namespace xanadu::foundation::utf8

namespace xanadu::core {
namespace utf8 = ::xanadu::foundation::utf8;
} // namespace xanadu::core
