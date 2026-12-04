#pragma once

#include <xanadu/core/buffer_store.hpp>
#include <xanadu/foundation/result.hpp>
#include <xanadu/core/span.hpp>

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace xanadu::core {

enum class BufferSource : std::uint8_t {
    OriginalSnapshot = 0,
    LocalAppend = 1,
    ExternalTransclusion = 2
};

struct Piece {
    BufferSource source{BufferSource::OriginalSnapshot};
    DocumentId origin_doc_id;
    std::uint32_t byte_offset{0};
    std::uint32_t byte_length{0};

    auto operator<=>(const Piece&) const = default;
};

class PieceTable {
public:
    PieceTable(DocumentId self_id, std::shared_ptr<BufferStore> store);

    // Initializes the piece table with a single piece referencing the registered immutable snapshot of self_id.
    Result<std::monostate, CoreError> load_original_snapshot();

    // Restores pieces and local append buffer directly (used by LinkStore when loading saved xanadu:// notes).
    Result<std::monostate, CoreError> restore_raw(std::vector<Piece> pieces, std::string append_buffer);

    [[nodiscard]] std::uint32_t byte_length() const noexcept { return total_bytes_; }
    [[nodiscard]] std::span<const Piece> pieces() const noexcept { return pieces_; }
    [[nodiscard]] std::string_view local_append_buffer() const noexcept { return append_buffer_; }
    [[nodiscard]] const DocumentId& self_doc_id() const noexcept { return self_id_; }
    [[nodiscard]] const std::shared_ptr<BufferStore>& buffer_store() const noexcept { return store_; }

    // Checks whether logical_offset lies on a valid UTF-8 codepoint boundary.
    [[nodiscard]] bool is_valid_utf8_boundary(std::uint32_t logical_offset) const noexcept;

    Result<std::monostate, CoreError> insert_utf8(std::uint32_t logical_offset, std::string_view utf8_text);
    Result<std::monostate, CoreError> erase_range(LogicalRange range);
    Result<std::monostate, CoreError> transclude(std::uint32_t logical_offset, const SpanRef& foreign_span);

    [[nodiscard]] Result<std::string, CoreError> materialize_slice(LogicalRange range) const;
    [[nodiscard]] std::string materialize_all() const;

    // Finds every live logical range in this PieceTable that transcludes (or overlaps) the given I-space SpanRef.
    [[nodiscard]] std::vector<std::pair<LogicalRange, SpanRef>> locate_origin_span(const SpanRef& query) const;

    // Decomposes a logical range into its underlying I-space SpanRefs.
    [[nodiscard]] Result<std::vector<SpanRef>, CoreError> resolve_to_origin_spans(LogicalRange range) const;

private:
    [[nodiscard]] std::string_view piece_view(const Piece& p) const noexcept;
    void coalesce_adjacent_pieces();
    void split_piece_at(std::uint32_t logical_offset, std::size_t& out_insert_index);

    DocumentId self_id_;
    std::shared_ptr<BufferStore> store_;
    std::string append_buffer_;
    std::vector<Piece> pieces_;
    std::uint32_t total_bytes_{0};
};

} // namespace xanadu::core
