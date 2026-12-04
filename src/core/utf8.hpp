#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace xanadu::core::utf8 {

enum class SnapDirection : std::uint8_t {
    Floor,
    Ceil,
    Nearest
};

[[nodiscard]] bool is_valid(std::string_view sv) noexcept;
[[nodiscard]] std::string sanitize(std::string_view sv);

// Precondition: sv is valid UTF-8.
[[nodiscard]] bool is_codepoint_boundary(std::string_view sv, std::size_t byte_offset) noexcept;

// Decodes one UTF-8 codepoint starting at byte_offset; advances byte_offset to next codepoint.
// Returns U+FFFD on invalid sequence and advances by 1 byte.
[[nodiscard]] char32_t decode_next(std::string_view sv, std::size_t& byte_offset) noexcept;

// Snaps an arbitrary byte offset to a valid UTF-8 codepoint boundary.
[[nodiscard]] std::size_t snap_to_codepoint_boundary(
    std::string_view sv, std::size_t byte_offset, SnapDirection dir = SnapDirection::Floor) noexcept;

// Snaps an arbitrary byte offset to a grapheme-cluster-safe boundary (handles combining marks,
// variation selectors, and ZWJ sequences).
[[nodiscard]] std::size_t snap_to_grapheme_boundary(
    std::string_view sv, std::size_t byte_offset, SnapDirection dir = SnapDirection::Floor) noexcept;

[[nodiscard]] std::size_t prev_grapheme_boundary(std::string_view sv, std::size_t byte_offset) noexcept;
[[nodiscard]] std::size_t next_grapheme_boundary(std::string_view sv, std::size_t byte_offset) noexcept;

} // namespace xanadu::core::utf8
