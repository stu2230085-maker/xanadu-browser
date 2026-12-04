#include <xanadu/protocols/gemtext_ingest.hpp>

#include <cctype>
#include <string>
#include <vector>

namespace xanadu::ingest {

namespace {

std::string_view trim_left_ws(std::string_view sv) noexcept {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t')) {
        sv.remove_prefix(1);
    }
    return sv;
}

std::string_view trim_ws(std::string_view sv) noexcept {
    sv = trim_left_ws(sv);
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r')) {
        sv.remove_suffix(1);
    }
    return sv;
}

} // namespace

Result<IngestOutput, IngestError> ingest_gemtext(
    const net::ParsedUri& base_uri,
    std::string_view utf8_gemtext,
    std::shared_ptr<core::BufferStore> buffer_store) {

    std::string body;
    body.reserve(utf8_gemtext.size());

    std::vector<core::StandoffAnnotation> annotations;
    std::vector<OutboundHrefRecord> outbound_links;
    std::string title;

    bool in_pre = false;
    std::uint32_t pre_start = 0;
    std::string pre_alt;

    std::size_t pos = 0;
    while (pos <= utf8_gemtext.size()) {
        const auto nl = utf8_gemtext.find('\n', pos);
        std::string_view line = (nl == std::string_view::npos)
            ? utf8_gemtext.substr(pos)
            : utf8_gemtext.substr(pos, nl - pos);
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }

        const bool is_last = (nl == std::string_view::npos);
        pos = is_last ? (utf8_gemtext.size() + 1) : (nl + 1);

        if (line.starts_with("```")) {
            if (!in_pre) {
                in_pre = true;
                pre_start = static_cast<std::uint32_t>(body.size());
                pre_alt = std::string(trim_ws(line.substr(3)));
            } else {
                const auto pre_end = static_cast<std::uint32_t>(body.size());
                if (pre_end > pre_start) {
                    core::StandoffAnnotation ann;
                    ann.range = core::LogicalRange{pre_start, pre_end};
                    ann.kind = core::AnnotationKind::Preformatted;
                    ann.preserve_whitespace = true;
                    ann.tag_name = "pre";
                    if (!pre_alt.empty()) {
                        ann.set_attr("alt", pre_alt);
                    }
                    annotations.push_back(std::move(ann));
                }
                in_pre = false;
                pre_alt.clear();
            }
            continue;
        }

        if (in_pre) {
            body.append(line);
            body.push_back('\n');
            continue;
        }

        if (line.empty()) {
            continue;
        }

        const auto line_start = static_cast<std::uint32_t>(body.size());

        // Headings: #, ##, ###
        if (line.starts_with("###")) {
            const auto text = trim_ws(line.substr(3));
            body.append(text);
            const auto line_end = static_cast<std::uint32_t>(body.size());
            body.push_back('\n');
            if (line_end > line_start) {
                core::StandoffAnnotation ann;
                ann.range = core::LogicalRange{line_start, line_end};
                ann.kind = core::AnnotationKind::Heading;
                ann.level_or_depth = 3;
                ann.tag_name = "h3";
                annotations.push_back(std::move(ann));
            }
            continue;
        }
        if (line.starts_with("##")) {
            const auto text = trim_ws(line.substr(2));
            body.append(text);
            const auto line_end = static_cast<std::uint32_t>(body.size());
            body.push_back('\n');
            if (line_end > line_start) {
                core::StandoffAnnotation ann;
                ann.range = core::LogicalRange{line_start, line_end};
                ann.kind = core::AnnotationKind::Heading;
                ann.level_or_depth = 2;
                ann.tag_name = "h2";
                annotations.push_back(std::move(ann));
            }
            continue;
        }
        if (line.starts_with("#")) {
            const auto text = trim_ws(line.substr(1));
            if (title.empty() && !text.empty()) {
                title = std::string(text);
            }
            body.append(text);
            const auto line_end = static_cast<std::uint32_t>(body.size());
            body.push_back('\n');
            if (line_end > line_start) {
                core::StandoffAnnotation ann;
                ann.range = core::LogicalRange{line_start, line_end};
                ann.kind = core::AnnotationKind::Heading;
                ann.level_or_depth = 1;
                ann.tag_name = "h1";
                annotations.push_back(std::move(ann));
            }
            continue;
        }

        // Link line: => <URL> [optional label]
        if (line.starts_with("=>")) {
            std::string_view rest = trim_left_ws(line.substr(2));
            std::size_t ws = 0;
            while (ws < rest.size() && rest[ws] != ' ' && rest[ws] != '\t') {
                ++ws;
            }
            const std::string_view raw_url = rest.substr(0, ws);
            const std::string_view label = (ws < rest.size()) ? trim_ws(rest.substr(ws)) : std::string_view{};
            const std::string_view display = label.empty() ? raw_url : label;

            if (!raw_url.empty()) {
                std::string resolved_str(raw_url);
                if (auto res_uri = net::resolve_uri(base_uri, raw_url); res_uri.is_ok()) {
                    resolved_str = res_uri.value().canonical_str(true);
                }

                body.append(display);
                const auto line_end = static_cast<std::uint32_t>(body.size());
                body.push_back('\n');

                if (line_end > line_start) {
                    core::StandoffAnnotation ann;
                    ann.range = core::LogicalRange{line_start, line_end};
                    ann.kind = core::AnnotationKind::Link;
                    ann.tag_name = "a";
                    ann.href = resolved_str;
                    annotations.push_back(std::move(ann));

                    outbound_links.push_back(OutboundHrefRecord{
                        core::LogicalRange{line_start, line_end},
                        std::move(resolved_str)});
                }
            }
            continue;
        }

        // Unordered list item: "* "
        if (line.starts_with("* ")) {
            const auto text = trim_ws(line.substr(2));
            body.append(text);
            const auto line_end = static_cast<std::uint32_t>(body.size());
            body.push_back('\n');
            if (line_end > line_start) {
                core::StandoffAnnotation ann;
                ann.range = core::LogicalRange{line_start, line_end};
                ann.kind = core::AnnotationKind::ListItem;
                ann.tag_name = "li";
                annotations.push_back(std::move(ann));
            }
            continue;
        }

        // Blockquote: ">"
        if (line.starts_with(">")) {
            const auto text = trim_ws(line.substr(1));
            body.append(text);
            const auto line_end = static_cast<std::uint32_t>(body.size());
            body.push_back('\n');
            if (line_end > line_start) {
                core::StandoffAnnotation ann;
                ann.range = core::LogicalRange{line_start, line_end};
                ann.kind = core::AnnotationKind::Blockquote;
                ann.tag_name = "blockquote";
                annotations.push_back(std::move(ann));
            }
            continue;
        }

        // Standard paragraph line
        body.append(line);
        const auto line_end = static_cast<std::uint32_t>(body.size());
        body.push_back('\n');
        if (line_end > line_start) {
            core::StandoffAnnotation ann;
            ann.range = core::LogicalRange{line_start, line_end};
            ann.kind = core::AnnotationKind::Paragraph;
            ann.tag_name = "p";
            annotations.push_back(std::move(ann));
        }
    }

    // Close unclosed preformatted fence gracefully
    if (in_pre) {
        const auto pre_end = static_cast<std::uint32_t>(body.size());
        if (pre_end > pre_start) {
            core::StandoffAnnotation ann;
            ann.range = core::LogicalRange{pre_start, pre_end};
            ann.kind = core::AnnotationKind::Preformatted;
            ann.preserve_whitespace = true;
            ann.tag_name = "pre";
            annotations.push_back(std::move(ann));
        }
    }

    if (title.empty()) {
        title = base_uri.host.empty() ? base_uri.canonical_str() : base_uri.host;
    }

    auto doc_res = core::XanaduDocument::create_immutable_snapshot(
        base_uri.canonical_str(),
        std::move(title),
        core::DocumentOriginKind::GeminiText,
        std::move(body),
        std::move(buffer_store));
    if (doc_res.is_err()) {
        return make_err(IngestError::CoreFailure);
    }

    auto doc = std::move(doc_res.value());
    for (auto& ann : annotations) {
        (void)doc->add_annotation(std::move(ann));
    }

    IngestOutput out;
    out.document = std::move(doc);
    out.outbound_links = std::move(outbound_links);
    return out;
}

} // namespace xanadu::ingest
