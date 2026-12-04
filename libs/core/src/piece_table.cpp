#include <xanadu/core/piece_table.hpp>
#include <xanadu/foundation/utf8.hpp>

#include <algorithm>

namespace xanadu::core {

PieceTable::PieceTable(DocumentId self_id, std::shared_ptr<BufferStore> store)
    : self_id_(std::move(self_id)), store_(std::move(store)) {}

std::string_view PieceTable::piece_view(const Piece& p) const noexcept {
    if (p.source == BufferSource::LocalAppend) {
        if (p.byte_offset + p.byte_length <= append_buffer_.size()) {
            return std::string_view(append_buffer_).substr(p.byte_offset, p.byte_length);
        }
        return {};
    }
    if (!store_) {
        return {};
    }
    auto buf = store_->find(p.origin_doc_id);
    if (!buf || p.byte_offset + p.byte_length > buf->size()) {
        return {};
    }
    return std::string_view(*buf).substr(p.byte_offset, p.byte_length);
}

Result<std::monostate, CoreError> PieceTable::load_original_snapshot() {
    if (!store_) {
        return make_err(CoreError::UnknownSourceBuffer);
    }
    auto buf = store_->find(self_id_);
    if (!buf) {
        return make_err(CoreError::UnknownSourceBuffer);
    }
    pieces_.clear();
    total_bytes_ = static_cast<std::uint32_t>(buf->size());
    if (total_bytes_ > 0) {
        pieces_.push_back(Piece{
            BufferSource::OriginalSnapshot,
            self_id_,
            0,
            total_bytes_
        });
    }
    return std::monostate{};
}

Result<std::monostate, CoreError> PieceTable::restore_raw(std::vector<Piece> pieces, std::string append_buffer) {
    if (!utf8::is_valid(append_buffer)) {
        return make_err(CoreError::InvalidUtf8);
    }

    std::uint32_t sum = 0;
    for (const auto& p : pieces) {
        if (p.source == BufferSource::LocalAppend) {
            if (p.byte_offset + p.byte_length > append_buffer.size()) {
                return make_err(CoreError::OutOfRange);
            }
            if (!utf8::is_codepoint_boundary(append_buffer, p.byte_offset) ||
                !utf8::is_codepoint_boundary(append_buffer, p.byte_offset + p.byte_length)) {
                return make_err(CoreError::InvalidUtf8Boundary);
            }
        } else {
            if (!store_) {
                return make_err(CoreError::UnknownSourceBuffer);
            }
            auto buf = store_->find(p.origin_doc_id);
            if (!buf) {
                return make_err(CoreError::UnknownSourceBuffer);
            }
            if (p.byte_offset + p.byte_length > buf->size()) {
                return make_err(CoreError::OutOfRange);
            }
            if (!utf8::is_codepoint_boundary(*buf, p.byte_offset) ||
                !utf8::is_codepoint_boundary(*buf, p.byte_offset + p.byte_length)) {
                return make_err(CoreError::InvalidUtf8Boundary);
            }
        }
        sum += p.byte_length;
    }

    append_buffer_ = std::move(append_buffer);
    pieces_ = std::move(pieces);
    total_bytes_ = sum;
    return std::monostate{};
}

bool PieceTable::is_valid_utf8_boundary(std::uint32_t logical_offset) const noexcept {
    if (logical_offset > total_bytes_) {
        return false;
    }
    if (logical_offset == 0 || logical_offset == total_bytes_) {
        return true;
    }
    std::uint32_t cursor = 0;
    for (const auto& p : pieces_) {
        if (logical_offset == cursor) {
            return true;
        }
        if (logical_offset < cursor + p.byte_length) {
            const std::uint32_t local_off = logical_offset - cursor;
            return utf8::is_codepoint_boundary(piece_view(p), local_off);
        }
        cursor += p.byte_length;
    }
    return false;
}

void PieceTable::split_piece_at(std::uint32_t logical_offset, std::size_t& out_insert_index) {
    std::uint32_t cursor = 0;
    for (std::size_t i = 0; i < pieces_.size(); ++i) {
        if (logical_offset == cursor) {
            out_insert_index = i;
            return;
        }
        const std::uint32_t piece_end = cursor + pieces_[i].byte_length;
        if (logical_offset < piece_end) {
            const std::uint32_t left_len = logical_offset - cursor;
            const std::uint32_t right_len = piece_end - logical_offset;
            Piece right = pieces_[i];
            right.byte_offset += left_len;
            right.byte_length = right_len;
            pieces_[i].byte_length = left_len;
            pieces_.insert(pieces_.begin() + static_cast<std::ptrdiff_t>(i + 1), std::move(right));
            out_insert_index = i + 1;
            return;
        }
        cursor = piece_end;
    }
    out_insert_index = pieces_.size();
}

void PieceTable::coalesce_adjacent_pieces() {
    if (pieces_.size() < 2) {
        return;
    }
    std::size_t write_idx = 0;
    for (std::size_t i = 1; i < pieces_.size(); ++i) {
        auto& prev = pieces_[write_idx];
        const auto& curr = pieces_[i];
        if (prev.source == curr.source &&
            prev.origin_doc_id == curr.origin_doc_id &&
            prev.byte_offset + prev.byte_length == curr.byte_offset) {
            prev.byte_length += curr.byte_length;
        } else {
            ++write_idx;
            if (write_idx != i) {
                pieces_[write_idx] = std::move(pieces_[i]);
            }
        }
    }
    pieces_.resize(write_idx + 1);
}

Result<std::monostate, CoreError> PieceTable::insert_utf8(std::uint32_t logical_offset, std::string_view utf8_text) {
    if (logical_offset > total_bytes_) {
        return make_err(CoreError::OutOfRange);
    }
    if (!utf8::is_valid(utf8_text)) {
        return make_err(CoreError::InvalidUtf8);
    }
    if (!is_valid_utf8_boundary(logical_offset)) {
        return make_err(CoreError::InvalidUtf8Boundary);
    }
    if (utf8_text.empty()) {
        return std::monostate{};
    }

    const auto append_off = static_cast<std::uint32_t>(append_buffer_.size());
    const auto insert_len = static_cast<std::uint32_t>(utf8_text.size());
    append_buffer_.append(utf8_text);

    std::size_t insert_idx = 0;
    split_piece_at(logical_offset, insert_idx);
    pieces_.insert(
        pieces_.begin() + static_cast<std::ptrdiff_t>(insert_idx),
        Piece{BufferSource::LocalAppend, self_id_, append_off, insert_len});
    total_bytes_ += insert_len;
    coalesce_adjacent_pieces();
    return std::monostate{};
}

Result<std::monostate, CoreError> PieceTable::erase_range(LogicalRange range) {
    if (range.start_byte > range.end_byte || range.end_byte > total_bytes_) {
        return make_err(CoreError::OutOfRange);
    }
    if (!is_valid_utf8_boundary(range.start_byte) || !is_valid_utf8_boundary(range.end_byte)) {
        return make_err(CoreError::InvalidUtf8Boundary);
    }
    if (range.empty()) {
        return std::monostate{};
    }

    std::size_t end_idx = 0;
    split_piece_at(range.end_byte, end_idx);
    std::size_t start_idx = 0;
    split_piece_at(range.start_byte, start_idx);
    // Note: if start_byte split a piece before end_idx, recalculate end_idx safely
    std::uint32_t cursor = 0;
    end_idx = pieces_.size();
    for (std::size_t i = 0; i < pieces_.size(); ++i) {
        if (cursor == range.end_byte) {
            end_idx = i;
            break;
        }
        cursor += pieces_[i].byte_length;
    }

    pieces_.erase(
        pieces_.begin() + static_cast<std::ptrdiff_t>(start_idx),
        pieces_.begin() + static_cast<std::ptrdiff_t>(end_idx));
    total_bytes_ -= range.length();
    coalesce_adjacent_pieces();
    return std::monostate{};
}

Result<std::monostate, CoreError> PieceTable::transclude(std::uint32_t logical_offset, const SpanRef& foreign_span) {
    if (logical_offset > total_bytes_) {
        return make_err(CoreError::OutOfRange);
    }
    if (!is_valid_utf8_boundary(logical_offset)) {
        return make_err(CoreError::InvalidUtf8Boundary);
    }
    if (foreign_span.empty()) {
        return std::monostate{};
    }
    if (!store_) {
        return make_err(CoreError::UnknownSourceBuffer);
    }
    auto buf = store_->find(foreign_span.doc_id);
    if (!buf) {
        return make_err(CoreError::UnknownSourceBuffer);
    }
    if (foreign_span.end_offset() > buf->size()) {
        return make_err(CoreError::OutOfRange);
    }
    if (!utf8::is_codepoint_boundary(*buf, foreign_span.byte_offset) ||
        !utf8::is_codepoint_boundary(*buf, foreign_span.end_offset())) {
        return make_err(CoreError::InvalidUtf8Boundary);
    }

    std::size_t insert_idx = 0;
    split_piece_at(logical_offset, insert_idx);
    const BufferSource src = (foreign_span.doc_id == self_id_)
        ? BufferSource::OriginalSnapshot
        : BufferSource::ExternalTransclusion;

    pieces_.insert(
        pieces_.begin() + static_cast<std::ptrdiff_t>(insert_idx),
        Piece{src, foreign_span.doc_id, foreign_span.byte_offset, foreign_span.byte_length});
    total_bytes_ += foreign_span.byte_length;
    coalesce_adjacent_pieces();
    return std::monostate{};
}

Result<std::string, CoreError> PieceTable::materialize_slice(LogicalRange range) const {
    if (range.start_byte > range.end_byte || range.end_byte > total_bytes_) {
        return make_err(CoreError::OutOfRange);
    }
    if (!is_valid_utf8_boundary(range.start_byte) || !is_valid_utf8_boundary(range.end_byte)) {
        return make_err(CoreError::InvalidUtf8Boundary);
    }
    std::string out;
    out.reserve(range.length());
    std::uint32_t cursor = 0;
    for (const auto& p : pieces_) {
        const std::uint32_t piece_end = cursor + p.byte_length;
        if (piece_end > range.start_byte && cursor < range.end_byte) {
            const std::uint32_t ov_start = std::max(cursor, range.start_byte);
            const std::uint32_t ov_end = std::min(piece_end, range.end_byte);
            const std::uint32_t local_off = ov_start - cursor;
            const std::uint32_t local_len = ov_end - ov_start;
            out.append(piece_view(p).substr(local_off, local_len));
        }
        cursor = piece_end;
        if (cursor >= range.end_byte) {
            break;
        }
    }
    return out;
}

std::string PieceTable::materialize_all() const {
    std::string out;
    out.reserve(total_bytes_);
    for (const auto& p : pieces_) {
        out.append(piece_view(p));
    }
    return out;
}

std::vector<std::pair<LogicalRange, SpanRef>> PieceTable::locate_origin_span(const SpanRef& query) const {
    std::vector<std::pair<LogicalRange, SpanRef>> matches;
    if (query.empty()) {
        return matches;
    }

    std::uint32_t cursor = 0;
    for (const auto& p : pieces_) {
        if (p.source != BufferSource::LocalAppend && p.origin_doc_id == query.doc_id) {
            const std::uint32_t p_start = p.byte_offset;
            const std::uint32_t p_end = p.byte_offset + p.byte_length;
            const std::uint32_t ov_start = std::max(p_start, query.byte_offset);
            const std::uint32_t ov_end = std::min(p_end, query.end_offset());
            if (ov_start < ov_end) {
                const std::uint32_t delta = ov_start - p_start;
                const std::uint32_t len = ov_end - ov_start;
                matches.emplace_back(
                    LogicalRange{cursor + delta, cursor + delta + len},
                    SpanRef{query.doc_id, ov_start, len});
            }
        }
        cursor += p.byte_length;
    }
    return matches;
}

Result<std::vector<SpanRef>, CoreError> PieceTable::resolve_to_origin_spans(LogicalRange range) const {
    if (range.start_byte > range.end_byte || range.end_byte > total_bytes_) {
        return make_err(CoreError::OutOfRange);
    }
    if (!is_valid_utf8_boundary(range.start_byte) || !is_valid_utf8_boundary(range.end_byte)) {
        return make_err(CoreError::InvalidUtf8Boundary);
    }

    std::vector<SpanRef> spans;
    std::uint32_t cursor = 0;
    for (const auto& p : pieces_) {
        const std::uint32_t piece_end = cursor + p.byte_length;
        if (piece_end > range.start_byte && cursor < range.end_byte) {
            const std::uint32_t ov_start = std::max(cursor, range.start_byte);
            const std::uint32_t ov_end = std::min(piece_end, range.end_byte);
            const std::uint32_t delta = ov_start - cursor;
            const std::uint32_t len = ov_end - ov_start;
            spans.push_back(SpanRef{p.origin_doc_id, p.byte_offset + delta, len});
        }
        cursor = piece_end;
        if (cursor >= range.end_byte) {
            break;
        }
    }
    return spans;
}

} // namespace xanadu::core
