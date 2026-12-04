#pragma once

#include <xanadu/core/annotation.hpp>
#include <xanadu/core/piece_table.hpp>
#include <xanadu/foundation/result.hpp>
#include <xanadu/core/span.hpp>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

namespace xanadu::core {

enum class DocumentOriginKind : std::uint8_t {
    WebHtml,
    GopherMenu,
    GopherText,
    LocalFile,
    XanaduNote,
    GeminiText,
    Feed
};

class XanaduDocument {
public:
    static Result<std::unique_ptr<XanaduDocument>, CoreError> create_immutable_snapshot(
        std::string canonical_uri,
        std::string title,
        DocumentOriginKind origin_kind,
        std::string utf8_content,
        std::shared_ptr<BufferStore> buffer_store);

    static std::unique_ptr<XanaduDocument> create_mutable_note(
        std::string canonical_xanadu_uri,
        std::string title,
        std::shared_ptr<BufferStore> buffer_store);

    [[nodiscard]] std::uint64_t instance_id() const noexcept { return instance_id_; }
    [[nodiscard]] const DocumentId& id() const noexcept { return doc_id_; }
    [[nodiscard]] const std::string& canonical_uri() const noexcept { return canonical_uri_; }
    [[nodiscard]] const std::string& title() const noexcept { return title_; }
    void set_title(std::string title) { title_ = std::move(title); ++revision_; }
    [[nodiscard]] DocumentOriginKind origin_kind() const noexcept { return origin_kind_; }
    [[nodiscard]] bool is_mutable() const noexcept { return is_mutable_; }
    [[nodiscard]] std::uint64_t revision() const noexcept { return revision_; }

    [[nodiscard]] std::uint32_t byte_length() const noexcept { return piece_table_.byte_length(); }
    [[nodiscard]] const PieceTable& piece_table() const noexcept { return piece_table_; }
    [[nodiscard]] PieceTable& piece_table_mut_unsafe() noexcept { return piece_table_; }
    [[nodiscard]] const AnnotationSet& annotations() const noexcept { return annotations_; }
    [[nodiscard]] AnnotationSet& annotations_mut() noexcept { return annotations_; }

    [[nodiscard]] std::string text_all() const { return piece_table_.materialize_all(); }
    [[nodiscard]] Result<std::string, CoreError> text_slice(LogicalRange range) const {
        return piece_table_.materialize_slice(range);
    }

    // Coordinated mutations (PieceTable + AnnotationSet rebase + revision bump)
    Result<std::monostate, CoreError> insert_utf8(std::uint32_t logical_offset, std::string_view utf8_text);
    Result<std::monostate, CoreError> erase_range(LogicalRange range);
    Result<std::monostate, CoreError> transclude(std::uint32_t logical_offset, const SpanRef& foreign_span);

    // Replaces the text inside a specific annotation (used by JS element.textContent = "...").
    // Allowed even on Web/Gopher snapshots when mutated via live DOM proxy.
    Result<std::monostate, CoreError> replace_annotation_text(AnnotationId id, std::string_view new_utf8_text);

    Result<AnnotationId, CoreError> add_annotation(StandoffAnnotation ann);
    bool remove_annotation(AnnotationId id) noexcept;
    Result<std::monostate, CoreError> set_annotation_attribute(
        AnnotationId id, std::string_view attr_name, std::string value);

    void bump_revision() noexcept { ++revision_; }

private:
    XanaduDocument(
        DocumentId doc_id,
        std::string canonical_uri,
        std::string title,
        DocumentOriginKind origin_kind,
        bool is_mutable,
        std::shared_ptr<BufferStore> buffer_store);

    std::uint64_t instance_id_{0};
    DocumentId doc_id_;
    std::string canonical_uri_;
    std::string title_;
    DocumentOriginKind origin_kind_{DocumentOriginKind::WebHtml};
    bool is_mutable_{false};
    std::uint64_t revision_{1};
    PieceTable piece_table_;
    AnnotationSet annotations_;
};

} // namespace xanadu::core
