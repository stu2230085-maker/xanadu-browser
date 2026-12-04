#pragma once

#include <xanadu/core/buffer_store.hpp>
#include <xanadu/foundation/result.hpp>
#include <xanadu/net/uri.hpp>
#include <xanadu/protocols/ingest_router.hpp>

#include <memory>
#include <string_view>

namespace xanadu::ingest {

// Lightweight zero-extra-dependency RSS 2.0 and Atom 1.0 XML feed parser.
// Converts feed entries into navigable XanaduDocument streams with resolved outbound links.
[[nodiscard]] bool looks_like_syndication_feed(std::string_view utf8_text) noexcept;

[[nodiscard]] Result<IngestOutput, IngestError> ingest_feed(
    const net::ParsedUri& base_uri,
    std::string_view utf8_xml,
    std::shared_ptr<core::BufferStore> buffer_store);

} // namespace xanadu::ingest
