#pragma once

#include <xanadu/core/buffer_store.hpp>
#include <xanadu/core/document.hpp>
#include <xanadu/foundation/result.hpp>
#include <xanadu/core/span.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace xanadu::core {

enum class LinkType : std::uint8_t {
    Hyperlink = 0,
    Transclusion = 1,
    UserSpanLink = 2
};

struct LinkRecord {
    std::int64_t link_id{0};
    SpanRef source;
    SpanRef target;
    LinkType type{LinkType::Hyperlink};
    std::int64_t created_at_unix_ms{0};
};

struct ImageTransclusionRecord {
    std::int64_t link_id{0};
    DocumentId source_doc_id;
    std::uint32_t source_offset{0};
    ImageSpanRef target_image;
    std::int64_t created_at_unix_ms{0};
};

// SQLite3-backed bidirectional link graph + persistent local xanadu:// document store.
class LinkStore {
public:
    // Pass ":memory:" for ephemeral in-memory unit-test databases.
    static Result<LinkStore, CoreError> open(const std::filesystem::path& db_path);

    ~LinkStore();
    LinkStore(LinkStore&&) noexcept;
    LinkStore& operator=(LinkStore&&) noexcept;

    LinkStore(const LinkStore&) = delete;
    LinkStore& operator=(const LinkStore&) = delete;

    Result<std::int64_t, CoreError> put_link(const SpanRef& source, const SpanRef& target, LinkType type);

    Result<std::monostate, CoreError> replace_document_outbound_links(
        const DocumentId& source_doc,
        std::span<const std::pair<SpanRef, std::pair<SpanRef, LinkType>>> links);

    [[nodiscard]] Result<std::vector<LinkRecord>, CoreError> get_forward_links(const DocumentId& source_doc) const;
    [[nodiscard]] Result<std::vector<LinkRecord>, CoreError> get_backlinks(const DocumentId& target_doc) const;
    [[nodiscard]] Result<std::vector<LinkRecord>, CoreError> get_backlinks_overlapping(const SpanRef& target_span) const;
    [[nodiscard]] Result<std::vector<LinkRecord>, CoreError> list_all_links(std::size_t limit = 4096) const;

    // Rectangular image transclusion persistence (ImageSpanRef)
    Result<std::int64_t, CoreError> put_image_transclusion(
        const DocumentId& source_doc,
        std::uint32_t source_offset,
        const ImageSpanRef& target_image);
    [[nodiscard]] Result<std::vector<ImageTransclusionRecord>, CoreError> get_image_transclusions_from(
        const DocumentId& source_doc) const;
    [[nodiscard]] Result<std::vector<ImageTransclusionRecord>, CoreError> get_image_backlinks(
        const DocumentId& origin_doc) const;
    [[nodiscard]] Result<std::vector<ImageTransclusionRecord>, CoreError> list_all_image_transclusions(
        std::size_t limit = 2048) const;

    // Local xanadu:// synthesis note persistence (transactional with BufferStore snapshots + pieces + annotations).
    Result<std::monostate, CoreError> save_xanadu_document(const XanaduDocument& doc);
    Result<std::unique_ptr<XanaduDocument>, CoreError> load_xanadu_document(
        std::string_view canonical_xanadu_uri,
        std::shared_ptr<BufferStore> buffer_store) const;
    [[nodiscard]] Result<std::vector<std::string>, CoreError> list_xanadu_documents() const;

private:
    struct Impl;
    explicit LinkStore(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

} // namespace xanadu::core
