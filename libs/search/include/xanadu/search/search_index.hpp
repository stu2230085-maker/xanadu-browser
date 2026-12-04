#pragma once

#include <xanadu/core/document.hpp>
#include <xanadu/core/span.hpp>
#include <xanadu/foundation/result.hpp>
#include <xanadu/privacy/persistence_guard.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace xanadu::search {

enum class IndexOutcome : std::uint8_t {
    Indexed = 0,
    SkippedEphemeralTor = 1
};

struct SearchQuery {
    std::string text;
    std::uint32_t origin_kind_mask{0xFFFFFFFFU}; // Bitmask of (1U << static_cast<uint32_t>(DocumentOriginKind))
    std::size_t limit{32};
};

struct SearchHit {
    core::SpanRef matched_span; // Exact UTF-8 byte offset & length inside the indexed document
    std::string canonical_uri;
    std::string title;
    core::DocumentOriginKind origin_kind{core::DocumentOriginKind::WebHtml};
    std::string snippet_utf8;
    std::uint32_t snippet_match_offset{0};
    std::uint32_t snippet_match_length{0};
    double score{0.0};
    bool used_short_query_fallback{false};
};

// Cross-protocol SQLite FTS5 (trigram) search engine with <3-codepoint CJK fallback
// and strict PersistenceGuard enforcement against ephemeral Tor/.onion indexing.
class SearchIndex {
public:
    static Result<SearchIndex, core::CoreError> open(const std::filesystem::path& db_path);

    ~SearchIndex();
    SearchIndex(SearchIndex&&) noexcept;
    SearchIndex& operator=(SearchIndex&&) noexcept;

    SearchIndex(const SearchIndex&) = delete;
    SearchIndex& operator=(const SearchIndex&) = delete;

    [[nodiscard]] Result<IndexOutcome, core::CoreError> index_document(
        const core::XanaduDocument& doc,
        const privacy::DocumentPrivacyContext& privacy_ctx);

    Result<std::monostate, core::CoreError> remove_document(const core::DocumentId& doc_id);

    [[nodiscard]] Result<std::vector<SearchHit>, core::CoreError> search(const SearchQuery& query) const;

    [[nodiscard]] Result<std::size_t, core::CoreError> document_count() const;
    [[nodiscard]] bool fts5_enabled() const noexcept;

private:
    struct Impl;
    explicit SearchIndex(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

} // namespace xanadu::search
