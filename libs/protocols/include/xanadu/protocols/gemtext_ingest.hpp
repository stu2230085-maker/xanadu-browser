#pragma once

#include <xanadu/core/buffer_store.hpp>
#include <xanadu/foundation/result.hpp>
#include <xanadu/net/uri.hpp>
#include <xanadu/protocols/ingest_router.hpp>

#include <memory>
#include <string_view>

namespace xanadu::ingest {

// Converts a text/gemini (Gemtext) document into a unified XanaduDocument with standoff annotations
// and resolved outbound links.
[[nodiscard]] Result<IngestOutput, IngestError> ingest_gemtext(
    const net::ParsedUri& base_uri,
    std::string_view utf8_gemtext,
    std::shared_ptr<core::BufferStore> buffer_store);

} // namespace xanadu::ingest
