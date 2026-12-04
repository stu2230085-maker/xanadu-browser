#pragma once

#include <xanadu/core/document.hpp>
#include <xanadu/core/span.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace xanadu::versioning {

enum class DiffKind : std::uint8_t {
    Unchanged,
    Moved,
    Modified,
    Deleted,
    Inserted
};

struct DiffRibbonLink {
    DiffKind kind{DiffKind::Unchanged};
    std::optional<core::SpanRef> old_span;
    std::optional<core::SpanRef> new_span;
    float similarity{1.0f};
};

struct DocumentDiffResult {
    core::DocumentId old_doc_id;
    core::DocumentId new_doc_id;
    std::vector<DiffRibbonLink> links;

    std::size_t unchanged_count{0};
    std::size_t moved_count{0};
    std::size_t modified_count{0};
    std::size_t deleted_count{0};
    std::size_t inserted_count{0};
};

// Xanadu-native paragraph diff engine:
// Stage 1: Exact hash match + O(N log N) Longest Increasing Subsequence (LIS) -> Unchanged vs Moved.
// Stage 2: UTF-8 codepoint trigram Jaccard similarity (>= modify_threshold) -> Modified.
// Stage 3: Remaining unmatched paragraphs -> Deleted / Inserted.
[[nodiscard]] DocumentDiffResult compute_document_diff(
    const core::XanaduDocument& old_doc,
    const core::XanaduDocument& new_doc,
    float modify_threshold = 0.45f);

} // namespace xanadu::versioning
