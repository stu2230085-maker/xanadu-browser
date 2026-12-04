#pragma once

#include <xanadu/core/buffer_store.hpp>
#include <xanadu/core/document.hpp>
#include <xanadu/foundation/result.hpp>
#include <xanadu/core/span.hpp>
#include <xanadu/net/fetcher.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace xanadu::ingest {

enum class IngestWarning : std::uint8_t {
    NonUtf8Converted,
    LossyReplacementOccurred,
    DomNodeLimitReached,
    AnnotationLimitReached,
    TextLengthLimitReached
};

struct OutboundHrefRecord {
    core::LogicalRange source_range;
    std::string target_canonical_uri;
};

struct IngestOutput {
    std::unique_ptr<core::XanaduDocument> document;
    std::vector<OutboundHrefRecord> outbound_links;
    std::vector<std::string> inline_scripts; // Extracted <script> blocks in document order
    std::string detected_encoding{"UTF-8"};
    std::vector<IngestWarning> warnings;
};

enum class IngestError : std::uint8_t {
    ParserInitFailed,
    EmptyDocument,
    UnsupportedFormat,
    CoreFailure
};

[[nodiscard]] Result<IngestOutput, IngestError> ingest_response(
    const net::FetchResponse& response,
    std::shared_ptr<core::BufferStore> buffer_store);

} // namespace xanadu::ingest

namespace xanadu {
namespace protocols = ::xanadu::ingest;
} // namespace xanadu
