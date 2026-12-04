#pragma once

#include <xanadu/core/buffer_store.hpp>
#include <xanadu/protocols/ingest_router.hpp>
#include <xanadu/net/uri.hpp>

#include <cstddef>
#include <memory>
#include <string_view>

namespace xanadu::ingest {

struct HtmlIngestLimits {
    std::size_t max_dom_nodes{200'000};
    std::size_t max_annotations{100'000};
    std::size_t max_text_bytes{8 * 1024 * 1024};
};

// Parses HTML5 (including malformed real-world HTML) via lexbor using an iterative DFS
// (immune to deep-nesting stack overflow) into a unified XanaduDocument.
[[nodiscard]] Result<IngestOutput, IngestError> ingest_html(
    const net::ParsedUri& base_uri,
    std::string_view utf8_html,
    std::shared_ptr<core::BufferStore> buffer_store,
    HtmlIngestLimits limits = {});

} // namespace xanadu::ingest
