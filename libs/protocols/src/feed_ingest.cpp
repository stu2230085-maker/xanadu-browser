#include <xanadu/protocols/feed_ingest.hpp>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <string>
#include <utility>
#include <vector>

namespace xanadu::ingest {

namespace {

std::string to_lower_ascii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

std::string_view trim_ws(std::string_view sv) noexcept {
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front())) != 0) sv.remove_prefix(1);
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back())) != 0) sv.remove_suffix(1);
    return sv;
}

void append_utf8_cp(std::string& out, std::uint32_t cp) {
    if (cp <= 0x7FU) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFU) {
        out.push_back(static_cast<char>(0xC0U | (cp >> 6)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    } else if (cp <= 0xFFFFU) {
        out.push_back(static_cast<char>(0xE0U | (cp >> 12)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 6) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    } else if (cp <= 0x10FFFFU) {
        out.push_back(static_cast<char>(0xF0U | (cp >> 18)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 12) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 6) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    }
}

std::string decode_xml_entities(std::string_view in) {
    std::string out;
    out.reserve(in.size());
    for (std::size_t i = 0; i < in.size(); ++i) {
        if (in[i] == '&') {
            const auto semi = in.find(';', i + 1);
            if (semi != std::string_view::npos && semi - i <= 12) {
                const auto ent = in.substr(i + 1, semi - i - 1);
                if (ent == "amp") { out.push_back('&'); i = semi; continue; }
                if (ent == "lt") { out.push_back('<'); i = semi; continue; }
                if (ent == "gt") { out.push_back('>'); i = semi; continue; }
                if (ent == "quot") { out.push_back('"'); i = semi; continue; }
                if (ent == "apos") { out.push_back('\''); i = semi; continue; }
                if (ent.starts_with("#x") || ent.starts_with("#X")) {
                    std::uint32_t cp = 0;
                    const auto hex = ent.substr(2);
                    if (std::from_chars(hex.data(), hex.data() + hex.size(), cp, 16).ec == std::errc{}) {
                        append_utf8_cp(out, cp);
                        i = semi;
                        continue;
                    }
                } else if (ent.starts_with('#')) {
                    std::uint32_t cp = 0;
                    const auto dec = ent.substr(1);
                    if (std::from_chars(dec.data(), dec.data() + dec.size(), cp, 10).ec == std::errc{}) {
                        append_utf8_cp(out, cp);
                        i = semi;
                        continue;
                    }
                }
            }
        }
        out.push_back(in[i]);
    }
    return out;
}

std::string strip_html_tags_and_collapse_ws(std::string_view in) {
    std::string raw;
    raw.reserve(in.size());
    bool in_tag = false;
    for (char c : in) {
        if (c == '<') {
            in_tag = true;
            raw.push_back(' ');
        } else if (c == '>') {
            in_tag = false;
        } else if (!in_tag) {
            raw.push_back(c);
        }
    }
    std::string decoded = decode_xml_entities(raw);
    std::string collapsed;
    collapsed.reserve(decoded.size());
    bool prev_ws = true;
    for (char c : decoded) {
        if (std::isspace(static_cast<unsigned char>(c)) != 0) {
            if (!prev_ws) {
                collapsed.push_back(' ');
                prev_ws = true;
            }
        } else {
            collapsed.push_back(c);
            prev_ws = false;
        }
    }
    if (!collapsed.empty() && collapsed.back() == ' ') collapsed.pop_back();
    return collapsed;
}

std::string local_tag_name(std::string_view raw_name) {
    if (const auto colon = raw_name.rfind(':'); colon != std::string_view::npos) {
        raw_name = raw_name.substr(colon + 1);
    }
    return to_lower_ascii(raw_name);
}

std::string extract_xml_attr(std::string_view tag_inner, std::string_view attr_name) {
    std::size_t pos = 0;
    while (pos < tag_inner.size()) {
        while (pos < tag_inner.size() && std::isspace(static_cast<unsigned char>(tag_inner[pos])) != 0) ++pos;
        const std::size_t name_start = pos;
        while (pos < tag_inner.size() && tag_inner[pos] != '=' &&
               std::isspace(static_cast<unsigned char>(tag_inner[pos])) == 0) {
            ++pos;
        }
        const std::string key = to_lower_ascii(tag_inner.substr(name_start, pos - name_start));
        while (pos < tag_inner.size() && std::isspace(static_cast<unsigned char>(tag_inner[pos])) != 0) ++pos;
        if (pos >= tag_inner.size() || tag_inner[pos] != '=') {
            continue;
        }
        ++pos;
        while (pos < tag_inner.size() && std::isspace(static_cast<unsigned char>(tag_inner[pos])) != 0) ++pos;
        if (pos >= tag_inner.size()) break;

        std::string_view val;
        if (tag_inner[pos] == '"' || tag_inner[pos] == '\'') {
            const char q = tag_inner[pos++];
            const std::size_t val_start = pos;
            while (pos < tag_inner.size() && tag_inner[pos] != q) ++pos;
            val = tag_inner.substr(val_start, pos - val_start);
            if (pos < tag_inner.size()) ++pos;
        } else {
            const std::size_t val_start = pos;
            while (pos < tag_inner.size() && std::isspace(static_cast<unsigned char>(tag_inner[pos])) == 0) ++pos;
            val = tag_inner.substr(val_start, pos - val_start);
        }

        if (key == attr_name) {
            return decode_xml_entities(val);
        }
    }
    return {};
}

struct FeedItem {
    std::string title;
    std::string link;
    std::string published;
    std::string summary;
};

} // namespace

bool looks_like_syndication_feed(std::string_view utf8_text) noexcept {
    const std::size_t probe_len = std::min<std::size_t>(utf8_text.size(), 1024);
    const std::string head = to_lower_ascii(utf8_text.substr(0, probe_len));
    return head.find("<rss") != std::string::npos ||
           head.find("<feed") != std::string::npos ||
           head.find("<rdf:rdf") != std::string::npos;
}

Result<IngestOutput, IngestError> ingest_feed(
    const net::ParsedUri& base_uri,
    std::string_view utf8_xml,
    std::shared_ptr<core::BufferStore> buffer_store) {

    std::string feed_title;
    std::string feed_subtitle;
    std::vector<FeedItem> items;

    bool in_entry = false;
    FeedItem current_item;
    std::vector<std::string> tag_stack;
    std::string text_accum;

    std::size_t pos = 0;
    while (pos < utf8_xml.size()) {
        const auto lt = utf8_xml.find('<', pos);
        if (lt == std::string_view::npos) {
            text_accum.append(decode_xml_entities(utf8_xml.substr(pos)));
            break;
        }
        if (lt > pos) {
            text_accum.append(decode_xml_entities(utf8_xml.substr(pos, lt - pos)));
        }

        // Handle CDATA
        if (utf8_xml.substr(lt).starts_with("<![CDATA[")) {
            const auto end = utf8_xml.find("]]>", lt + 9);
            if (end == std::string_view::npos) break;
            text_accum.append(utf8_xml.substr(lt + 9, end - (lt + 9)));
            pos = end + 3;
            continue;
        }
        // Handle XML comments
        if (utf8_xml.substr(lt).starts_with("<!--")) {
            const auto end = utf8_xml.find("-->", lt + 4);
            if (end == std::string_view::npos) break;
            pos = end + 3;
            continue;
        }
        // Handle processing instructions / DOCTYPE
        if (utf8_xml.substr(lt).starts_with("<?") || utf8_xml.substr(lt).starts_with("<!")) {
            const auto gt = utf8_xml.find('>', lt + 2);
            if (gt == std::string_view::npos) break;
            pos = gt + 1;
            continue;
        }

        const auto gt = utf8_xml.find('>', lt + 1);
        if (gt == std::string_view::npos) break;

        std::string_view tag_content = trim_ws(utf8_xml.substr(lt + 1, gt - lt - 1));
        pos = gt + 1;

        if (tag_content.empty()) continue;

        if (tag_content.front() == '/') {
            const std::string closing = local_tag_name(trim_ws(tag_content.substr(1)));
            const std::string cleaned = strip_html_tags_and_collapse_ws(text_accum);
            text_accum.clear();

            if (in_entry) {
                if (closing == "item" || closing == "entry") {
                    if (!current_item.title.empty() || !current_item.link.empty() || !current_item.summary.empty()) {
                        items.push_back(std::move(current_item));
                    }
                    current_item = FeedItem{};
                    in_entry = false;
                } else if (closing == "title" && current_item.title.empty()) {
                    current_item.title = cleaned;
                } else if (closing == "link" && current_item.link.empty() && !cleaned.empty()) {
                    current_item.link = cleaned;
                } else if ((closing == "pubdate" || closing == "published" || closing == "updated" || closing == "date") &&
                           current_item.published.empty()) {
                    current_item.published = cleaned;
                } else if ((closing == "description" || closing == "summary" || closing == "content" || closing == "encoded") &&
                           current_item.summary.empty()) {
                    current_item.summary = cleaned;
                }
            } else {
                if (closing == "title" && feed_title.empty()) {
                    feed_title = cleaned;
                } else if ((closing == "description" || closing == "subtitle") && feed_subtitle.empty()) {
                    feed_subtitle = cleaned;
                }
            }

            if (!tag_stack.empty() && tag_stack.back() == closing) {
                tag_stack.pop_back();
            }
            continue;
        }

        bool self_closing = false;
        if (tag_content.back() == '/') {
            self_closing = true;
            tag_content.remove_suffix(1);
            tag_content = trim_ws(tag_content);
        }

        std::size_t name_end = 0;
        while (name_end < tag_content.size() &&
               std::isspace(static_cast<unsigned char>(tag_content[name_end])) == 0) {
            ++name_end;
        }
        const std::string tag_name = local_tag_name(tag_content.substr(0, name_end));
        const std::string_view attrs = (name_end < tag_content.size())
            ? tag_content.substr(name_end)
            : std::string_view{};

        text_accum.clear();

        if (tag_name == "item" || tag_name == "entry") {
            in_entry = true;
            current_item = FeedItem{};
        } else if (in_entry && tag_name == "link") {
            const std::string href = extract_xml_attr(attrs, "href");
            const std::string rel = to_lower_ascii(extract_xml_attr(attrs, "rel"));
            if (!href.empty() && (rel.empty() || rel == "alternate" || current_item.link.empty())) {
                current_item.link = href;
            }
        }

        if (!self_closing) {
            tag_stack.push_back(tag_name);
        }
    }

    if (feed_title.empty()) {
        feed_title = base_uri.host.empty() ? "Syndication Feed" : (base_uri.host + " Feed");
    }

    std::string body;
    std::vector<core::StandoffAnnotation> annotations;
    std::vector<OutboundHrefRecord> outbound_links;

    // Feed Header
    {
        const auto start = static_cast<std::uint32_t>(body.size());
        body.append(feed_title);
        const auto end = static_cast<std::uint32_t>(body.size());
        body.push_back('\n');
        core::StandoffAnnotation h1;
        h1.range = core::LogicalRange{start, end};
        h1.kind = core::AnnotationKind::Heading;
        h1.level_or_depth = 1;
        h1.tag_name = "h1";
        annotations.push_back(std::move(h1));
    }

    if (!feed_subtitle.empty()) {
        const auto start = static_cast<std::uint32_t>(body.size());
        body.append(feed_subtitle);
        const auto end = static_cast<std::uint32_t>(body.size());
        body.push_back('\n');
        core::StandoffAnnotation p;
        p.range = core::LogicalRange{start, end};
        p.kind = core::AnnotationKind::Paragraph;
        p.tag_name = "p";
        annotations.push_back(std::move(p));
    }

    for (const auto& item : items) {
        std::string resolved_link;
        if (!item.link.empty()) {
            if (auto r = net::resolve_uri(base_uri, item.link); r.is_ok()) {
                resolved_link = r.value().canonical_str(true);
            } else {
                resolved_link = item.link;
            }
        }

        const std::string item_title = item.title.empty() ? resolved_link : item.title;
        if (!item_title.empty()) {
            const auto start = static_cast<std::uint32_t>(body.size());
            body.append(item_title);
            const auto end = static_cast<std::uint32_t>(body.size());
            body.push_back('\n');

            core::StandoffAnnotation h2;
            h2.range = core::LogicalRange{start, end};
            h2.kind = core::AnnotationKind::Heading;
            h2.level_or_depth = 2;
            h2.tag_name = "h2";
            annotations.push_back(std::move(h2));

            if (!resolved_link.empty()) {
                core::StandoffAnnotation a;
                a.range = core::LogicalRange{start, end};
                a.kind = core::AnnotationKind::Link;
                a.tag_name = "a";
                a.href = resolved_link;
                annotations.push_back(std::move(a));
                outbound_links.push_back(OutboundHrefRecord{
                    core::LogicalRange{start, end}, resolved_link});
            }
        }

        if (!item.published.empty()) {
            const auto start = static_cast<std::uint32_t>(body.size());
            body.append(item.published);
            const auto end = static_cast<std::uint32_t>(body.size());
            body.push_back('\n');
            core::StandoffAnnotation em;
            em.range = core::LogicalRange{start, end};
            em.kind = core::AnnotationKind::Emphasis;
            em.tag_name = "time";
            annotations.push_back(std::move(em));
        }

        if (!item.summary.empty()) {
            const auto start = static_cast<std::uint32_t>(body.size());
            body.append(item.summary);
            const auto end = static_cast<std::uint32_t>(body.size());
            body.push_back('\n');
            core::StandoffAnnotation p;
            p.range = core::LogicalRange{start, end};
            p.kind = core::AnnotationKind::Paragraph;
            p.tag_name = "p";
            annotations.push_back(std::move(p));
        }
    }

    auto doc_res = core::XanaduDocument::create_immutable_snapshot(
        base_uri.canonical_str(),
        std::move(feed_title),
        core::DocumentOriginKind::Feed,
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
