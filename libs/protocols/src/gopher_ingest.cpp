#include <xanadu/protocols/gopher_ingest.hpp>

#include <charconv>
#include <string>

namespace xanadu::ingest {

namespace {

std::string build_gopher_target_uri(
    char item_type,
    std::string_view selector,
    std::string_view host,
    std::string_view port_str) {

    // RFC 4266 / Gopher+ 'h' HTML URL convention: selector starts with "URL:"
    if (item_type == 'h') {
        if (selector.starts_with("URL:") || selector.starts_with("url:")) {
            const std::string_view target = selector.substr(4);
            if (auto parsed = net::parse_uri(target); parsed.is_ok()) {
                return parsed.value().canonical_str(true);
            }
            return std::string(target);
        }
    }

    std::string raw = "gopher://";
    raw.append(host);
    if (!port_str.empty() && port_str != "70" && port_str != "0") {
        raw.push_back(':');
        raw.append(port_str);
    }
    raw.push_back('/');
    raw.push_back(item_type);
    raw.append(selector);

    if (auto parsed = net::parse_uri(raw); parsed.is_ok()) {
        return parsed.value().canonical_str();
    }
    return raw;
}

std::string gopher_marker_for_type(char item_type, bool& out_navigable) noexcept {
    out_navigable = true;
    switch (item_type) {
        case '0': return "[TXT] ";
        case '1': return "[DIR] ";
        case '7': return "[ ? ] ";
        case 'h': return "[WEB] ";
        case '3': out_navigable = false; return "[ERR] ";
        case 'g':
        case 'I': out_navigable = false; return "[IMG] ";
        case 's': out_navigable = false; return "[SND] ";
        case '4':
        case '5':
        case '6':
        case '9': out_navigable = false; return "[BIN] ";
        case '8': out_navigable = false; return "[TEL] ";
        default:  out_navigable = false; return "[---] ";
    }
}

struct PendingAnn {
    core::StandoffAnnotation ann;
};

} // namespace

Result<IngestOutput, IngestError> ingest_gopher_menu(
    const net::ParsedUri& base_uri,
    std::string_view utf8_gophermap,
    std::shared_ptr<core::BufferStore> buffer_store) {

    std::string extracted_text;
    extracted_text.reserve(utf8_gophermap.size());

    std::vector<PendingAnn> pending_anns;
    std::vector<OutboundHrefRecord> outbound;

    std::size_t pos = 0;
    while (pos < utf8_gophermap.size()) {
        std::size_t eol = utf8_gophermap.find('\n', pos);
        if (eol == std::string_view::npos) {
            eol = utf8_gophermap.size();
        }
        std::string_view line = utf8_gophermap.substr(pos, eol - pos);
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        pos = (eol < utf8_gophermap.size()) ? (eol + 1) : utf8_gophermap.size();

        // RFC 1436 menu terminator line "."
        if (line == ".") {
            break;
        }
        if (line.empty()) {
            continue;
        }

        const char item_type = line[0];
        const std::string_view rest = line.substr(1);

        // Split by TAB: <display>\t<selector>\t<host>\t<port>
        const std::size_t t1 = rest.find('\t');
        const std::string_view display = (t1 == std::string_view::npos) ? rest : rest.substr(0, t1);
        std::string_view selector;
        std::string_view host;
        std::string_view port;
        if (t1 != std::string_view::npos) {
            const std::size_t t2 = rest.find('\t', t1 + 1);
            selector = (t2 == std::string_view::npos) ? rest.substr(t1 + 1) : rest.substr(t1 + 1, t2 - (t1 + 1));
            if (t2 != std::string_view::npos) {
                const std::size_t t3 = rest.find('\t', t2 + 1);
                host = (t3 == std::string_view::npos) ? rest.substr(t2 + 1) : rest.substr(t2 + 1, t3 - (t2 + 1));
                if (t3 != std::string_view::npos) {
                    const std::size_t t4 = rest.find('\t', t3 + 1);
                    port = (t4 == std::string_view::npos) ? rest.substr(t3 + 1) : rest.substr(t3 + 1, t4 - (t3 + 1));
                }
            }
        }

        const auto line_start = static_cast<std::uint32_t>(extracted_text.size());
        extracted_text.append(display);
        const auto text_end = static_cast<std::uint32_t>(extracted_text.size());
        extracted_text.push_back('\n');
        const auto line_end = static_cast<std::uint32_t>(extracted_text.size());

        if (item_type == 'i') {
            core::StandoffAnnotation info_ann;
            info_ann.range = core::LogicalRange{line_start, line_end};
            info_ann.kind = core::AnnotationKind::Paragraph;
            info_ann.layer = core::AnnotationLayer::Original;
            info_ann.preserve_whitespace = true;
            info_ann.compact_margin = true;
            info_ann.tag_name = "p";
            pending_anns.push_back(PendingAnn{std::move(info_ann)});
        } else {
            bool navigable = true;
            const std::string marker = gopher_marker_for_type(item_type, navigable);

            core::StandoffAnnotation item_ann;
            item_ann.range = core::LogicalRange{line_start, line_end};
            item_ann.kind = core::AnnotationKind::ListItem;
            item_ann.layer = core::AnnotationLayer::Original;
            item_ann.preserve_whitespace = true;
            item_ann.compact_margin = true;
            item_ann.navigable = navigable;
            item_ann.tag_name = "li";
            item_ann.marker_or_note = marker;
            pending_anns.push_back(PendingAnn{std::move(item_ann)});

            if (navigable && !host.empty() && text_end > line_start) {
                const std::string target_uri = build_gopher_target_uri(item_type, selector, host, port);
                core::StandoffAnnotation link_ann;
                link_ann.range = core::LogicalRange{line_start, text_end};
                link_ann.kind = core::AnnotationKind::Link;
                link_ann.layer = core::AnnotationLayer::Original;
                link_ann.navigable = true;
                link_ann.tag_name = "a";
                link_ann.href = target_uri;
                link_ann.style.underline = true;
                pending_anns.push_back(PendingAnn{std::move(link_ann)});

                outbound.push_back(OutboundHrefRecord{
                    core::LogicalRange{line_start, text_end},
                    target_uri
                });
            }
        }
    }

    const std::string title = base_uri.host.empty() ? base_uri.canonical_str() : ("Gopher: " + base_uri.host);
    auto doc_res = core::XanaduDocument::create_immutable_snapshot(
        base_uri.canonical_str(),
        title,
        core::DocumentOriginKind::GopherMenu,
        std::move(extracted_text),
        std::move(buffer_store));
    if (doc_res.is_err()) {
        return make_err(IngestError::CoreFailure);
    }

    auto doc = std::move(doc_res.value());
    for (auto& pa : pending_anns) {
        (void)doc->add_annotation(std::move(pa.ann));
    }

    IngestOutput out;
    out.document = std::move(doc);
    out.outbound_links = std::move(outbound);
    return out;
}

Result<IngestOutput, IngestError> ingest_gopher_text(
    const net::ParsedUri& base_uri,
    std::string_view utf8_text,
    std::shared_ptr<core::BufferStore> buffer_store) {

    // Normalize CRLF -> LF and strip optional RFC 1436 trailing ".\r\n"
    std::string normalized;
    normalized.reserve(utf8_text.size());
    for (std::size_t i = 0; i < utf8_text.size(); ++i) {
        if (utf8_text[i] == '\r') {
            if (i + 1 < utf8_text.size() && utf8_text[i + 1] == '\n') {
                continue;
            }
            normalized.push_back('\n');
        } else {
            normalized.push_back(utf8_text[i]);
        }
    }
    if (normalized.ends_with("\n.\n")) {
        normalized.resize(normalized.size() - 2);
    } else if (normalized.ends_with("\n.")) {
        normalized.resize(normalized.size() - 1);
    }

    const auto total_len = static_cast<std::uint32_t>(normalized.size());
    const std::string title = base_uri.gopher_selector.empty()
        ? base_uri.canonical_str()
        : base_uri.gopher_selector;

    auto doc_res = core::XanaduDocument::create_immutable_snapshot(
        base_uri.canonical_str(),
        title,
        core::DocumentOriginKind::GopherText,
        std::move(normalized),
        std::move(buffer_store));
    if (doc_res.is_err()) {
        return make_err(IngestError::CoreFailure);
    }

    auto doc = std::move(doc_res.value());
    if (total_len > 0) {
        core::StandoffAnnotation pre;
        pre.range = core::LogicalRange{0, total_len};
        pre.kind = core::AnnotationKind::Preformatted;
        pre.layer = core::AnnotationLayer::Original;
        pre.preserve_whitespace = true;
        pre.tag_name = "pre";
        (void)doc->add_annotation(std::move(pre));
    }

    IngestOutput out;
    out.document = std::move(doc);
    return out;
}

} // namespace xanadu::ingest
