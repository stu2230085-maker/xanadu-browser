#include "core/utf8.hpp"

#include <algorithm>

namespace xanadu::core::utf8 {

namespace {

bool is_combining_or_extend(char32_t cp) noexcept {
    // Unicode combining diacritical marks, Japanese combining dakuten/handakuten (U+3099..U+309A),
    // variation selectors (U+FE00..U+FE0F, U+E0100..U+E01EF), and Fitzpatrick skin tone modifiers.
    return (cp >= 0x0300 && cp <= 0x036F) ||
           (cp >= 0x1AB0 && cp <= 0x1AFF) ||
           (cp >= 0x1DC0 && cp <= 0x1DFF) ||
           (cp >= 0x20D0 && cp <= 0x20FF) ||
           (cp == 0x3099 || cp == 0x309A) ||
           (cp >= 0xFE00 && cp <= 0xFE0F) ||
           (cp >= 0xFE20 && cp <= 0xFE2F) ||
           (cp >= 0x1F3FB && cp <= 0x1F3FF) ||
           (cp >= 0xE0100 && cp <= 0xE01EF);
}

bool is_zwj(char32_t cp) noexcept {
    return cp == 0x200D;
}

bool is_valid_sequence_at(std::string_view sv, std::size_t i, std::size_t& out_len, char32_t& out_cp) noexcept {
    if (i >= sv.size()) {
        return false;
    }
    const auto b0 = static_cast<std::uint8_t>(sv[i]);
    if (b0 <= 0x7F) {
        out_len = 1;
        out_cp = b0;
        return true;
    }
    if ((b0 & 0xE0) == 0xC0) {
        if (i + 1 >= sv.size()) return false;
        const auto b1 = static_cast<std::uint8_t>(sv[i + 1]);
        if ((b1 & 0xC0) != 0x80) return false;
        const char32_t cp = (static_cast<char32_t>(b0 & 0x1F) << 6) | static_cast<char32_t>(b1 & 0x3F);
        if (cp < 0x80) return false;
        out_len = 2;
        out_cp = cp;
        return true;
    }
    if ((b0 & 0xF0) == 0xE0) {
        if (i + 2 >= sv.size()) return false;
        const auto b1 = static_cast<std::uint8_t>(sv[i + 1]);
        const auto b2 = static_cast<std::uint8_t>(sv[i + 2]);
        if ((b1 & 0xC0) != 0x80 || (b2 & 0xC0) != 0x80) return false;
        const char32_t cp = (static_cast<char32_t>(b0 & 0x0F) << 12) |
                            (static_cast<char32_t>(b1 & 0x3F) << 6) |
                            static_cast<char32_t>(b2 & 0x3F);
        if (cp < 0x800 || (cp >= 0xD800 && cp <= 0xDFFF)) return false;
        out_len = 3;
        out_cp = cp;
        return true;
    }
    if ((b0 & 0xF8) == 0xF0) {
        if (i + 3 >= sv.size()) return false;
        const auto b1 = static_cast<std::uint8_t>(sv[i + 1]);
        const auto b2 = static_cast<std::uint8_t>(sv[i + 2]);
        const auto b3 = static_cast<std::uint8_t>(sv[i + 3]);
        if ((b1 & 0xC0) != 0x80 || (b2 & 0xC0) != 0x80 || (b3 & 0xC0) != 0x80) return false;
        const char32_t cp = (static_cast<char32_t>(b0 & 0x07) << 18) |
                            (static_cast<char32_t>(b1 & 0x3F) << 12) |
                            (static_cast<char32_t>(b2 & 0x3F) << 6) |
                            static_cast<char32_t>(b3 & 0x3F);
        if (cp < 0x10000 || cp > 0x10FFFF) return false;
        out_len = 4;
        out_cp = cp;
        return true;
    }
    return false;
}

} // namespace

bool is_valid(std::string_view sv) noexcept {
    std::size_t i = 0;
    while (i < sv.size()) {
        std::size_t len = 0;
        char32_t cp = 0;
        if (!is_valid_sequence_at(sv, i, len, cp)) {
            return false;
        }
        i += len;
    }
    return true;
}

std::string sanitize(std::string_view sv) {
    if (is_valid(sv)) {
        return std::string(sv);
    }
    std::string out;
    out.reserve(sv.size());
    std::size_t i = 0;
    while (i < sv.size()) {
        std::size_t len = 0;
        char32_t cp = 0;
        if (is_valid_sequence_at(sv, i, len, cp)) {
            out.append(sv.substr(i, len));
            i += len;
        } else {
            out.append("\xEF\xBF\xBD"); // U+FFFD replacement character
            ++i;
        }
    }
    return out;
}

bool is_codepoint_boundary(std::string_view sv, std::size_t byte_offset) noexcept {
    if (byte_offset > sv.size()) {
        return false;
    }
    if (byte_offset == 0 || byte_offset == sv.size()) {
        return true;
    }
    const auto b = static_cast<std::uint8_t>(sv[byte_offset]);
    return (b & 0xC0) != 0x80;
}

char32_t decode_next(std::string_view sv, std::size_t& byte_offset) noexcept {
    if (byte_offset >= sv.size()) {
        return 0;
    }
    std::size_t len = 0;
    char32_t cp = 0;
    if (is_valid_sequence_at(sv, byte_offset, len, cp)) {
        byte_offset += len;
        return cp;
    }
    ++byte_offset;
    return 0xFFFD;
}

std::size_t snap_to_codepoint_boundary(
    std::string_view sv, std::size_t byte_offset, SnapDirection dir) noexcept {
    if (byte_offset >= sv.size()) {
        return sv.size();
    }
    if (is_codepoint_boundary(sv, byte_offset)) {
        return byte_offset;
    }

    std::size_t floor_pos = byte_offset;
    while (floor_pos > 0 && !is_codepoint_boundary(sv, floor_pos)) {
        --floor_pos;
    }
    if (dir == SnapDirection::Floor) {
        return floor_pos;
    }

    std::size_t ceil_pos = byte_offset;
    while (ceil_pos < sv.size() && !is_codepoint_boundary(sv, ceil_pos)) {
        ++ceil_pos;
    }
    if (dir == SnapDirection::Ceil) {
        return ceil_pos;
    }
    return (byte_offset - floor_pos <= ceil_pos - byte_offset) ? floor_pos : ceil_pos;
}

std::size_t next_grapheme_boundary(std::string_view sv, std::size_t byte_offset) noexcept {
    if (byte_offset >= sv.size()) {
        return sv.size();
    }
    std::size_t pos = snap_to_codepoint_boundary(sv, byte_offset, SnapDirection::Floor);
    if (pos >= sv.size()) {
        return sv.size();
    }

    char32_t prev_cp = decode_next(sv, pos);
    // Keep CRLF together as one grapheme cluster
    if (prev_cp == U'\r' && pos < sv.size() && sv[pos] == '\n') {
        return pos + 1;
    }

    while (pos < sv.size()) {
        std::size_t peek = pos;
        const char32_t next_cp = decode_next(sv, peek);
        if (is_combining_or_extend(next_cp)) {
            pos = peek;
            prev_cp = next_cp;
            continue;
        }
        if (is_zwj(next_cp)) {
            pos = peek;
            // Consume the joined codepoint after ZWJ as well
            if (pos < sv.size()) {
                prev_cp = decode_next(sv, pos);
            }
            continue;
        }
        break;
    }
    return pos;
}

std::size_t prev_grapheme_boundary(std::string_view sv, std::size_t byte_offset) noexcept {
    if (byte_offset == 0) {
        return 0;
    }
    const std::size_t target = std::min(byte_offset, sv.size());
    std::size_t cur = 0;
    std::size_t prev = 0;
    while (cur < target) {
        prev = cur;
        cur = next_grapheme_boundary(sv, cur);
    }
    return prev;
}

std::size_t snap_to_grapheme_boundary(
    std::string_view sv, std::size_t byte_offset, SnapDirection dir) noexcept {
    if (byte_offset == 0) {
        return 0;
    }
    if (byte_offset >= sv.size()) {
        return sv.size();
    }
    std::size_t prev = 0;
    std::size_t cur = 0;
    while (cur < byte_offset) {
        prev = cur;
        cur = next_grapheme_boundary(sv, cur);
    }
    if (cur == byte_offset) {
        return cur;
    }
    if (dir == SnapDirection::Floor) {
        return prev;
    }
    if (dir == SnapDirection::Ceil) {
        return cur;
    }
    return (byte_offset - prev <= cur - byte_offset) ? prev : cur;
}

} // namespace xanadu::core::utf8
