#pragma once

#include <xanadu/core/buffer_store.hpp>
#include <xanadu/protocols/ingest_router.hpp>
#include <xanadu/net/uri.hpp>

#include <memory>
#include <string_view>

namespace xanadu::ingest {

// Parses RFC 1436 Gophermap (type '1') into a unified XanaduDocument with standoff Link/ListItem/Paragraph annotations.
[[nodiscard]] Result<IngestOutput, IngestError> ingest_gopher_menu(
    const net::ParsedUri& base_uri,
    std::string_view utf8_gophermap,
    std::shared_ptr<core::BufferStore> buffer_store);

// Wraps RFC 1436 Gopher plain text (type '0') into a unified XanaduDocument with a Preformatted annotation.
[[nodiscard]] Result<IngestOutput, IngestError> ingest_gopher_text(
    const net::ParsedUri& base_uri,
    std::string_view utf8_text,
    std::shared_ptr<core::BufferStore> buffer_store);

} // namespace xanadu::ingest
