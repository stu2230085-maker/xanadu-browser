#pragma once

#include <compare>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

namespace xanadu::core {

struct DocumentId {
    std::string value; // Immutable snapshot: "<canonical_uri>#fnv:<16hex>"; Mutable xanadu://: "<canonical_uri>"

    [[nodiscard]] bool empty() const noexcept { return value.empty(); }
    auto operator<=>(const DocumentId&) const = default;
};

struct SpanRef {
    DocumentId doc_id;
    std::uint32_t byte_offset{0};
    std::uint32_t byte_length{0};

    [[nodiscard]] constexpr std::uint32_t end_offset() const noexcept { return byte_offset + byte_length; }
    [[nodiscard]] constexpr bool empty() const noexcept { return byte_length == 0; }
    auto operator<=>(const SpanRef&) const = default;
};

// UTF-8 Object Replacement Character (U+FFFC) used to anchor inline/block images in PieceTable
// so existing UTF-8 boundary and AnnotationSet edit rebasing invariants remain 100% intact.
inline constexpr std::string_view kObjectReplacementCharUtf8 = "\xEF\xBF\xBC";

struct NormalizedRect {
    float x{0.0f};
    float y{0.0f};
    float w{1.0f};
    float h{1.0f};

    [[nodiscard]] constexpr bool is_valid() const noexcept {
        return x >= 0.0f && y >= 0.0f && w > 0.0f && h > 0.0f &&
               (x + w) <= 1.0001f && (y + h) <= 1.0001f;
    }
    auto operator<=>(const NormalizedRect&) const = default;
};

struct ImageSpanRef {
    DocumentId origin_doc_id;
    std::string image_uri;
    NormalizedRect crop{};

    [[nodiscard]] bool empty() const noexcept { return image_uri.empty() || !crop.is_valid(); }
    auto operator<=>(const ImageSpanRef&) const = default;
};

struct LogicalRange {
    std::uint32_t start_byte{0};
    std::uint32_t end_byte{0};

    [[nodiscard]] constexpr std::uint32_t length() const noexcept {
        return end_byte >= start_byte ? (end_byte - start_byte) : 0;
    }
    [[nodiscard]] constexpr bool empty() const noexcept { return start_byte >= end_byte; }
    [[nodiscard]] constexpr bool overlaps(const LogicalRange& other) const noexcept {
        return start_byte < other.end_byte && other.start_byte < end_byte;
    }
    auto operator<=>(const LogicalRange&) const = default;
};

enum class CoreError : std::uint8_t {
    OutOfRange,
    InvalidUtf8,
    InvalidUtf8Boundary,
    UnknownSourceBuffer,
    ImmutableDocument,
    DatabaseError,
    NotFound
};

// Deterministic 64-bit FNV-1a snapshot ID generator for immutable documents.
[[nodiscard]] inline DocumentId make_snapshot_doc_id(std::string_view canonical_uri, std::string_view utf8_content) {
    std::uint64_t hash = 14695981039346656037ULL;
    for (char c : utf8_content) {
        hash ^= static_cast<std::uint64_t>(static_cast<unsigned char>(c));
        hash *= 1099511628211ULL;
    }
    static constexpr char kHex[] = "0123456789abcdef";
    std::string suffix = "#fnv:";
    suffix.reserve(21);
    for (int i = 15; i >= 0; --i) {
        suffix.push_back(kHex[(hash >> (i * 4)) & 0xFU]);
    }
    std::string id(canonical_uri);
    id.append(suffix);
    return DocumentId{std::move(id)};
}

} // namespace xanadu::core

template <>
struct std::hash<xanadu::core::DocumentId> {
    std::size_t operator()(const xanadu::core::DocumentId& id) const noexcept {
        return std::hash<std::string>{}(id.value);
    }
};
