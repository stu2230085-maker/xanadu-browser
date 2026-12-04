#include <xanadu/core/document.hpp>
#include <xanadu/foundation/utf8.hpp>

#include <atomic>

namespace xanadu::core {

namespace {
std::atomic<std::uint64_t> g_next_doc_instance_id{1};
} // namespace

XanaduDocument::XanaduDocument(
    DocumentId doc_id,
    std::string canonical_uri,
    std::string title,
    DocumentOriginKind origin_kind,
    bool is_mutable,
    std::shared_ptr<BufferStore> buffer_store)
    : instance_id_(g_next_doc_instance_id.fetch_add(1, std::memory_order_relaxed)),
      doc_id_(std::move(doc_id)),
      canonical_uri_(std::move(canonical_uri)),
      title_(std::move(title)),
      origin_kind_(origin_kind),
      is_mutable_(is_mutable),
      piece_table_(doc_id_, std::move(buffer_store)) {}

Result<std::unique_ptr<XanaduDocument>, CoreError> XanaduDocument::create_immutable_snapshot(
    std::string canonical_uri,
    std::string title,
    DocumentOriginKind origin_kind,
    std::string utf8_content,
    std::shared_ptr<BufferStore> buffer_store) {

    if (!buffer_store) {
        return make_err(CoreError::UnknownSourceBuffer);
    }
    if (!utf8::is_valid(utf8_content)) {
        return make_err(CoreError::InvalidUtf8);
    }

    const DocumentId doc_id = make_snapshot_doc_id(canonical_uri, utf8_content);
    auto reg = buffer_store->register_immutable(doc_id, std::move(utf8_content));
    if (reg.is_err()) {
        return make_err(reg.error());
    }

    auto doc = std::unique_ptr<XanaduDocument>(new XanaduDocument(
        doc_id, std::move(canonical_uri), std::move(title), origin_kind, false, std::move(buffer_store)));
    auto loaded = doc->piece_table_.load_original_snapshot();
    if (loaded.is_err()) {
        return make_err(loaded.error());
    }
    return doc;
}

std::unique_ptr<XanaduDocument> XanaduDocument::create_mutable_note(
    std::string canonical_xanadu_uri,
    std::string title,
    std::shared_ptr<BufferStore> buffer_store) {
    DocumentId doc_id{canonical_xanadu_uri};
    return std::unique_ptr<XanaduDocument>(new XanaduDocument(
        std::move(doc_id),
        std::move(canonical_xanadu_uri),
        std::move(title),
        DocumentOriginKind::XanaduNote,
        true,
        std::move(buffer_store)));
}

Result<std::monostate, CoreError> XanaduDocument::insert_utf8(std::uint32_t logical_offset, std::string_view utf8_text) {
    if (!is_mutable_) {
        return make_err(CoreError::ImmutableDocument);
    }
    auto res = piece_table_.insert_utf8(logical_offset, utf8_text);
    if (res.is_err()) {
        return res;
    }
    annotations_.rebase_on_edit(logical_offset, 0, static_cast<std::uint32_t>(utf8_text.size()));
    ++revision_;
    return std::monostate{};
}

Result<std::monostate, CoreError> XanaduDocument::erase_range(LogicalRange range) {
    if (!is_mutable_) {
        return make_err(CoreError::ImmutableDocument);
    }
    auto res = piece_table_.erase_range(range);
    if (res.is_err()) {
        return res;
    }
    annotations_.rebase_on_edit(range.start_byte, range.length(), 0);
    ++revision_;
    return std::monostate{};
}

Result<std::monostate, CoreError> XanaduDocument::transclude(std::uint32_t logical_offset, const SpanRef& foreign_span) {
    if (!is_mutable_) {
        return make_err(CoreError::ImmutableDocument);
    }
    auto res = piece_table_.transclude(logical_offset, foreign_span);
    if (res.is_err()) {
        return res;
    }
    annotations_.rebase_on_edit(logical_offset, 0, foreign_span.byte_length);
    ++revision_;
    return std::monostate{};
}

Result<std::monostate, CoreError> XanaduDocument::replace_annotation_text(
    AnnotationId id, std::string_view new_utf8_text) {

    const StandoffAnnotation* ann = annotations_.get(id);
    if (ann == nullptr) {
        return make_err(CoreError::NotFound);
    }
    if (!utf8::is_valid(new_utf8_text)) {
        return make_err(CoreError::InvalidUtf8);
    }

    const LogicalRange old_range = ann->range;
    if (!old_range.empty()) {
        auto erased = piece_table_.erase_range(old_range);
        if (erased.is_err()) {
            return erased;
        }
    }
    if (!new_utf8_text.empty()) {
        auto inserted = piece_table_.insert_utf8(old_range.start_byte, new_utf8_text);
        if (inserted.is_err()) {
            return inserted;
        }
    }
    annotations_.rebase_on_edit(
        old_range.start_byte,
        old_range.length(),
        static_cast<std::uint32_t>(new_utf8_text.size()),
        id);
    ++revision_;
    return std::monostate{};
}

Result<AnnotationId, CoreError> XanaduDocument::add_annotation(StandoffAnnotation ann) {
    if (!piece_table_.is_valid_utf8_boundary(ann.range.start_byte) ||
        !piece_table_.is_valid_utf8_boundary(ann.range.end_byte)) {
        return make_err(CoreError::InvalidUtf8Boundary);
    }
    auto res = annotations_.add(std::move(ann), piece_table_.byte_length());
    if (res.is_ok()) {
        ++revision_;
    }
    return res;
}

bool XanaduDocument::remove_annotation(AnnotationId id) noexcept {
    if (annotations_.remove(id)) {
        ++revision_;
        return true;
    }
    return false;
}

Result<std::monostate, CoreError> XanaduDocument::set_annotation_attribute(
    AnnotationId id, std::string_view attr_name, std::string value) {
    auto* ann = annotations_.get_mut(id);
    if (ann == nullptr) {
        return make_err(CoreError::NotFound);
    }
    if (attr_name == "id") {
        annotations_.update_dom_id(id, std::move(value));
    } else {
        ann->set_attr(attr_name, std::move(value));
    }
    ++revision_;
    return std::monostate{};
}

} // namespace xanadu::core
