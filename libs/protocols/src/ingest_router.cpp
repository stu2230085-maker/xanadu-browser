#include <xanadu/protocols/ingest_router.hpp>

#include <xanadu/protocols/encoding_normalizer.hpp>
#include <xanadu/protocols/gopher_ingest.hpp>
#include <xanadu/protocols/html_ingest.hpp>

namespace xanadu::ingest {

Result<IngestOutput, IngestError> ingest_response(
    const net::FetchResponse& response,
    std::shared_ptr<core::BufferStore> buffer_store) {

    const bool is_html = (response.mime_type == "text/html" || response.mime_type == "application/xhtml+xml");
    const bool is_gopher_menu =
        response.mime_type == "text/gopher-menu" ||
        ((response.final_uri.scheme == net::Scheme::Gopher || response.final_uri.scheme == net::Scheme::Gophers) &&
         response.final_uri.gopher_type != net::GopherItemKind::TextFile);

    NormalizedText norm = normalize_to_utf8(
        response.raw_bytes,
        response.header_charset,
        is_html);

    Result<IngestOutput, IngestError> res = [&]() {
        if (is_gopher_menu) {
            return ingest_gopher_menu(response.final_uri, norm.utf8_text, std::move(buffer_store));
        }
        if (is_html) {
            return ingest_html(response.final_uri, norm.utf8_text, std::move(buffer_store));
        }
        // Plain text (Gopher type '0', text/plain, JSON, etc.)
        return ingest_gopher_text(response.final_uri, norm.utf8_text, std::move(buffer_store));
    }();

    if (res.is_ok()) {
        res.value().detected_encoding = std::move(norm.detected_encoding);
        res.value().warnings.insert(
            res.value().warnings.begin(), norm.warnings.begin(), norm.warnings.end());
    }
    return res;
}

} // namespace xanadu::ingest
