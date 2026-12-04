#include <xanadu/protocols/html_ingest.hpp>

#include <xanadu/foundation/utf8.hpp>

#include <lexbor/dom/interfaces/attr.h>
#include <lexbor/dom/interfaces/character_data.h>
#include <lexbor/dom/interfaces/element.h>
#include <lexbor/dom/interfaces/node.h>
#include <lexbor/html/interfaces/document.h>
#include <lexbor/html/parser.h>

#include <algorithm>
#include <cctype>
#include <memory>
#include <string>
#include <vector>

namespace xanadu::ingest {

namespace {

struct LexborDocDeleter {
    void operator()(lxb_html_document_t* doc) const noexcept {
        if (doc != nullptr) {
            lxb_html_document_destroy(doc);
        }
    }
};
using UniqueLexborDoc = std::unique_ptr<lxb_html_document_t, LexborDocDeleter>;

std::string to_lower_ascii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

std::string_view element_tag_name(lxb_dom_element_t* el) noexcept {
    std::size_t len = 0;
    const lxb_char_t* name = lxb_dom_element_qualified_name(el, &len);
    if (name == nullptr || len == 0) {
        return {};
    }
    return std::string_view(reinterpret_cast<const char*>(name), len);
}

std::optional<std::string_view> element_attr(lxb_dom_element_t* el, std::string_view attr_name) noexcept {
    std::size_t val_len = 0;
    const lxb_char_t* val = lxb_dom_element_get_attribute(
        el,
        reinterpret_cast<const lxb_char_t*>(attr_name.data()),
        attr_name.size(),
        &val_len);
    if (val == nullptr) {
        return std::nullopt;
    }
    return std::string_view(reinterpret_cast<const char*>(val), val_len);
}

bool element_has_attr(lxb_dom_element_t* el, std::string_view attr_name) noexcept {
    return lxb_dom_element_has_attribute(
        el, reinterpret_cast<const lxb_char_t*>(attr_name.data()), attr_name.size());
}

bool inline_style_has_display_none(std::string_view style) {
    const std::string low = to_lower_ascii(style);
    const std::size_t pos = low.find("display");
    if (pos == std::string::npos) return false;
    const std::size_t colon = low.find(':', pos + 7);
    if (colon == std::string::npos) return false;
    std::size_t p = colon + 1;
    while (p < low.size() && std::isspace(static_cast<unsigned char>(low[p])) != 0) {
        ++p;
    }
    return std::string_view(low).substr(p).starts_with("none");
}

std::vector<std::string> split_ws_tokens(std::string_view sv) {
    std::vector<std::string> out;
    std::size_t i = 0;
    while (i < sv.size()) {
        while (i < sv.size() && std::isspace(static_cast<unsigned char>(sv[i])) != 0) ++i;
        const std::size_t start = i;
        while (i < sv.size() && std::isspace(static_cast<unsigned char>(sv[i])) == 0) ++i;
        if (i > start) {
            out.emplace_back(sv.substr(start, i - start));
        }
    }
    return out;
}

bool is_block_tag(std::string_view tag) noexcept {
    return tag == "h1" || tag == "h2" || tag == "h3" || tag == "h4" || tag == "h5" || tag == "h6" ||
           tag == "p" || tag == "pre" || tag == "blockquote" ||
           tag == "ul" || tag == "ol" || tag == "li" || tag == "hr" ||
           tag == "div" || tag == "section" || tag == "article" || tag == "main" ||
           tag == "nav" || tag == "header" || tag == "footer" || tag == "aside" ||
           tag == "table" || tag == "tr" || tag == "dt" || tag == "dd";
}

bool is_chrome_tag(std::string_view tag) noexcept {
    return tag == "nav" || tag == "header" || tag == "footer" || tag == "aside";
}

void ensure_newline(std::string& text) {
    if (!text.empty() && text.back() != '\n') {
        text.push_back('\n');
    }
}

void append_normalized_text(std::string& out, std::string_view src, bool preserve_ws, std::size_t max_bytes, bool& hit_limit) {
    if (out.size() >= max_bytes) {
        hit_limit = true;
        return;
    }
    if (preserve_ws) {
        const std::size_t avail = max_bytes - out.size();
        if (src.size() > avail) {
            const std::size_t safe = core::utf8::snap_to_codepoint_boundary(src, avail, core::utf8::SnapDirection::Floor);
            out.append(src.substr(0, safe));
            hit_limit = true;
        } else {
            out.append(src);
        }
        return;
    }

    bool prev_ws = out.empty() || out.back() == ' ' || out.back() == '\n' || out.back() == '\t';
    std::size_t i = 0;
    while (i < src.size()) {
        const auto c = static_cast<unsigned char>(src[i]);
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f') {
            if (!prev_ws) {
                if (out.size() + 1 > max_bytes) {
                    hit_limit = true;
                    return;
                }
                out.push_back(' ');
                prev_ws = true;
            }
            ++i;
        } else {
            // Copy one full UTF-8 codepoint atomically so we never split multibyte sequences
            std::size_t next = i + 1;
            while (next < src.size() && (static_cast<std::uint8_t>(src[next]) & 0xC0) == 0x80) {
                ++next;
            }
            const std::size_t cp_len = next - i;
            if (out.size() + cp_len > max_bytes) {
                hit_limit = true;
                return;
            }
            out.append(src.substr(i, cp_len));
            prev_ws = false;
            i = next;
        }
    }
}

void trim_trailing_space_before_newline(std::string& text) {
    while (!text.empty() && text.back() == ' ') {
        text.pop_back();
    }
}

std::string trim_ascii_ws(std::string_view sv) {
    std::size_t b = 0;
    std::size_t e = sv.size();
    while (b < e && std::isspace(static_cast<unsigned char>(sv[b])) != 0) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(sv[e - 1])) != 0) --e;
    return std::string(sv.substr(b, e - b));
}

int parse_clamped_colspan(std::string_view sv) {
    int val = 0;
    for (char c : sv) {
        if (c >= '0' && c <= '9') {
            val = val * 10 + (c - '0');
            if (val > 16) return 16;
        } else if (val > 0) {
            break;
        }
    }
    return std::clamp(val, 1, 16);
}

bool has_class_token(const std::vector<std::string>& classes, std::string_view needle) {
    return std::any_of(classes.begin(), classes.end(), [&](const std::string& c) {
        return c == needle;
    });
}

// Collect direct element children of a DOM node.
std::vector<lxb_dom_node_t*> element_children(lxb_dom_node_t* node) {
    std::vector<lxb_dom_node_t*> out;
    for (lxb_dom_node_t* c = node->first_child; c != nullptr; c = c->next) {
        if (c->type == LXB_DOM_NODE_TYPE_ELEMENT) {
            out.push_back(c);
        }
    }
    return out;
}

std::string collect_text_content(lxb_dom_node_t* node, int depth = 0) {
    if (node == nullptr || depth > 24) return {};
    if (node->type == LXB_DOM_NODE_TYPE_TEXT) {
        auto* cd = lxb_dom_interface_character_data(node);
        if (cd != nullptr && cd->data.data != nullptr && cd->data.length > 0) {
            return std::string(reinterpret_cast<const char*>(cd->data.data), cd->data.length);
        }
        return {};
    }
    std::string out;
    for (lxb_dom_node_t* c = node->first_child; c != nullptr; c = c->next) {
        out += collect_text_content(c, depth + 1);
    }
    return out;
}

// Bounded-depth MathML -> normalized TeX converter (prefers <annotation encoding="application/x-tex">).
std::string mathml_to_tex(lxb_dom_node_t* node, int depth = 0) {
    if (node == nullptr || depth > 24) return {};
    if (node->type == LXB_DOM_NODE_TYPE_TEXT) {
        auto* cd = lxb_dom_interface_character_data(node);
        if (cd == nullptr || cd->data.data == nullptr || cd->data.length == 0) return {};
        return trim_ascii_ws(std::string_view(reinterpret_cast<const char*>(cd->data.data), cd->data.length));
    }
    if (node->type != LXB_DOM_NODE_TYPE_ELEMENT) {
        return {};
    }

    auto* el = lxb_dom_interface_element(node);
    const std::string tag = to_lower_ascii(element_tag_name(el));

    if (tag == "annotation") {
        return {};
    }
    if (tag == "semantics") {
        // Prefer embedded LaTeX annotation if present (Wikipedia / arXiv standard)
        for (lxb_dom_node_t* c = node->first_child; c != nullptr; c = c->next) {
            if (c->type == LXB_DOM_NODE_TYPE_ELEMENT) {
                auto* cel = lxb_dom_interface_element(c);
                const std::string ctag = to_lower_ascii(element_tag_name(cel));
                if (ctag == "annotation") {
                    const auto enc = element_attr(cel, "encoding");
                    if (enc.has_value() && to_lower_ascii(*enc).find("tex") != std::string::npos) {
                        std::string raw_tex = trim_ascii_ws(collect_text_content(c, depth + 1));
                        if (!raw_tex.empty()) return raw_tex;
                    }
                }
            }
        }
    }
    if (tag == "mi" || tag == "mn" || tag == "mo" || tag == "mtext") {
        return trim_ascii_ws(collect_text_content(node, depth + 1));
    }
    if (tag == "mfrac") {
        const auto kids = element_children(node);
        if (kids.size() >= 2) {
            return "\\frac{" + mathml_to_tex(kids[0], depth + 1) + "}{" +
                   mathml_to_tex(kids[1], depth + 1) + "}";
        }
    }
    if (tag == "msup") {
        const auto kids = element_children(node);
        if (kids.size() >= 2) {
            return "{" + mathml_to_tex(kids[0], depth + 1) + "}^{" +
                   mathml_to_tex(kids[1], depth + 1) + "}";
        }
    }
    if (tag == "msub") {
        const auto kids = element_children(node);
        if (kids.size() >= 2) {
            return "{" + mathml_to_tex(kids[0], depth + 1) + "}_{" +
                   mathml_to_tex(kids[1], depth + 1) + "}";
        }
    }
    if (tag == "msubsup") {
        const auto kids = element_children(node);
        if (kids.size() >= 3) {
            return "{" + mathml_to_tex(kids[0], depth + 1) + "}_{" +
                   mathml_to_tex(kids[1], depth + 1) + "}^{" +
                   mathml_to_tex(kids[2], depth + 1) + "}";
        }
    }
    if (tag == "msqrt") {
        std::string inner;
        for (lxb_dom_node_t* c = node->first_child; c != nullptr; c = c->next) {
            inner += mathml_to_tex(c, depth + 1);
        }
        return "\\sqrt{" + inner + "}";
    }

    // Default container (<math>, <mrow>, <semantics>, <mstyle>, etc.)
    std::string out;
    for (lxb_dom_node_t* c = node->first_child; c != nullptr; c = c->next) {
        const std::string part = mathml_to_tex(c, depth + 1);
        if (!part.empty()) {
            if (!out.empty() && std::isalnum(static_cast<unsigned char>(out.back())) != 0 &&
                std::isalnum(static_cast<unsigned char>(part.front())) != 0) {
                out.push_back(' ');
            }
            out += part;
        }
    }
    return out;
}

struct DfsFrame {
    lxb_dom_node_t* node{nullptr};
    bool exiting{false};
    std::string tag_lower;
    bool created_annotation{false};
    std::size_t ann_index{0};
    bool pushed_pre{false};
    bool pushed_list{false};
    bool is_block{false};
    bool is_table_cell{false};
    bool populate_math_note_on_exit{false};
};

} // namespace

Result<IngestOutput, IngestError> ingest_html(
    const net::ParsedUri& base_uri,
    std::string_view utf8_html,
    std::shared_ptr<core::BufferStore> buffer_store,
    HtmlIngestLimits limits) {

    UniqueLexborDoc lxb_doc(lxb_html_document_create());
    if (!lxb_doc) {
        return make_err(IngestError::ParserInitFailed);
    }

    const lxb_status_t st = lxb_html_document_parse(
        lxb_doc.get(),
        reinterpret_cast<const lxb_char_t*>(utf8_html.data()),
        utf8_html.size());
    if (st != LXB_STATUS_OK) {
        return make_err(IngestError::ParserInitFailed);
    }

    net::ParsedUri effective_base = base_uri;
    std::string doc_title;
    std::string extracted_text;
    extracted_text.reserve(std::min<std::size_t>(utf8_html.size(), limits.max_text_bytes));

    std::vector<core::StandoffAnnotation> pending_anns;
    std::vector<OutboundHrefRecord> outbound_links;
    std::vector<std::string> inline_scripts;
    std::vector<IngestWarning> warnings;

    bool warned_nodes = false;
    bool warned_anns = false;
    bool warned_text = false;

    std::size_t visited_nodes = 0;
    int pre_depth = 0;
    struct ListState {
        bool ordered{false};
        int counter{0};
    };
    std::vector<ListState> list_stack;

    // 1. Scan <head> for <title> and <base href="..."> (iterative)
    if (lxb_doc->head != nullptr) {
        std::vector<lxb_dom_node_t*> head_stack;
        head_stack.push_back(lxb_dom_interface_node(lxb_doc->head));
        while (!head_stack.empty()) {
            lxb_dom_node_t* cur = head_stack.back();
            head_stack.pop_back();
            if (cur->type == LXB_DOM_NODE_TYPE_ELEMENT) {
                auto* el = lxb_dom_interface_element(cur);
                const std::string tag = to_lower_ascii(element_tag_name(el));
                if (tag == "base") {
                    if (auto href = element_attr(el, "href"); href.has_value()) {
                        if (auto resolved = net::resolve_uri(base_uri, *href); resolved.is_ok()) {
                            effective_base = std::move(resolved.value());
                        }
                    }
                } else if (tag == "title" && doc_title.empty()) {
                    for (lxb_dom_node_t* c = cur->first_child; c != nullptr; c = c->next) {
                        if (c->type == LXB_DOM_NODE_TYPE_TEXT) {
                            auto* cd = lxb_dom_interface_character_data(c);
                            doc_title.append(reinterpret_cast<const char*>(cd->data.data), cd->data.length);
                        }
                    }
                } else if (tag == "script" && !element_has_attr(el, "src")) {
                    std::string script_body;
                    for (lxb_dom_node_t* c = cur->first_child; c != nullptr; c = c->next) {
                        if (c->type == LXB_DOM_NODE_TYPE_TEXT) {
                            auto* cd = lxb_dom_interface_character_data(c);
                            script_body.append(reinterpret_cast<const char*>(cd->data.data), cd->data.length);
                        }
                    }
                    if (!script_body.empty()) {
                        inline_scripts.push_back(std::move(script_body));
                    }
                }
            }
            // Push children in reverse so left-to-right order is preserved
            std::vector<lxb_dom_node_t*> kids;
            for (lxb_dom_node_t* c = cur->first_child; c != nullptr; c = c->next) {
                kids.push_back(c);
            }
            for (auto it = kids.rbegin(); it != kids.rend(); ++it) {
                head_stack.push_back(*it);
            }
        }
    }

    // 2. Iterative DFS over <body> (or root document if <body> is absent)
    lxb_dom_node_t* root = lxb_doc->body != nullptr
        ? lxb_dom_interface_node(lxb_doc->body)
        : lxb_dom_interface_node(lxb_doc.get());

    std::vector<DfsFrame> stack;
    stack.reserve(256);
    if (root != nullptr) {
        stack.push_back(DfsFrame{root, false, {}, false, 0, false, false, false});
    }

    while (!stack.empty()) {
        DfsFrame frame = std::move(stack.back());
        stack.pop_back();

        if (frame.exiting) {
            if (frame.is_table_cell) {
                trim_trailing_space_before_newline(extracted_text);
            }
            if (frame.is_block) {
                while (!extracted_text.empty() &&
                       (extracted_text.back() == ' ' || extracted_text.back() == '\t')) {
                    extracted_text.pop_back();
                }
                ensure_newline(extracted_text);
            }
            if (frame.pushed_pre && pre_depth > 0) {
                --pre_depth;
            }
            if (frame.pushed_list && !list_stack.empty()) {
                list_stack.pop_back();
            }
            if (frame.created_annotation && frame.ann_index < pending_anns.size()) {
                auto& ann = pending_anns[frame.ann_index];
                ann.range.end_byte = static_cast<std::uint32_t>(extracted_text.size());
                if (frame.populate_math_note_on_exit && ann.range.end_byte > ann.range.start_byte) {
                    ann.marker_or_note = trim_ascii_ws(std::string_view(extracted_text).substr(
                        ann.range.start_byte, ann.range.end_byte - ann.range.start_byte));
                }
                if (ann.kind == core::AnnotationKind::Link && !ann.href.empty() && !ann.range.empty()) {
                    outbound_links.push_back(OutboundHrefRecord{ann.range, ann.href});
                }
            }
            if (frame.is_table_cell && extracted_text.size() < limits.max_text_bytes) {
                extracted_text.push_back('\t');
            }
            continue;
        }

        if (++visited_nodes > limits.max_dom_nodes) {
            if (!warned_nodes) {
                warnings.push_back(IngestWarning::DomNodeLimitReached);
                warned_nodes = true;
            }
            break;
        }

        lxb_dom_node_t* node = frame.node;
        if (node == nullptr) {
            continue;
        }

        if (node->type == LXB_DOM_NODE_TYPE_TEXT) {
            auto* cd = lxb_dom_interface_character_data(node);
            if (cd != nullptr && cd->data.data != nullptr && cd->data.length > 0) {
                const std::string_view sv(reinterpret_cast<const char*>(cd->data.data), cd->data.length);
                bool hit = false;
                append_normalized_text(extracted_text, sv, pre_depth > 0, limits.max_text_bytes, hit);
                if (hit && !warned_text) {
                    warnings.push_back(IngestWarning::TextLengthLimitReached);
                    warned_text = true;
                }
            }
            continue;
        }

        if (node->type != LXB_DOM_NODE_TYPE_ELEMENT) {
            // Document / fragment node: descend into children
            std::vector<lxb_dom_node_t*> kids;
            for (lxb_dom_node_t* c = node->first_child; c != nullptr; c = c->next) {
                kids.push_back(c);
            }
            for (auto it = kids.rbegin(); it != kids.rend(); ++it) {
                stack.push_back(DfsFrame{*it, false, {}, false, 0, false, false, false, false, false});
            }
            continue;
        }

        auto* el = lxb_dom_interface_element(node);
        const std::string tag = to_lower_ascii(element_tag_name(el));

        // Skip non-rendered subtrees (extract inline <script> for Step 5)
        if (tag == "script") {
            if (!element_has_attr(el, "src")) {
                std::string script_body;
                for (lxb_dom_node_t* c = node->first_child; c != nullptr; c = c->next) {
                    if (c->type == LXB_DOM_NODE_TYPE_TEXT) {
                        auto* cd = lxb_dom_interface_character_data(c);
                        script_body.append(reinterpret_cast<const char*>(cd->data.data), cd->data.length);
                    }
                }
                if (!script_body.empty()) {
                    inline_scripts.push_back(std::move(script_body));
                }
            }
            continue;
        }
        if (tag == "style" || tag == "noscript" || tag == "template" || tag == "svg" || tag == "head") {
            continue;
        }
        if (tag == "br") {
            trim_trailing_space_before_newline(extracted_text);
            if (extracted_text.size() < limits.max_text_bytes) {
                extracted_text.push_back('\n');
            }
            continue;
        }

        // <img>: anchor on a single U+FFFC (3 UTF-8 bytes) on its own line so UTF-8 boundaries and
        // PieceTable/StandoffAnnotation edit rebasing remain invariant.
        if (tag == "img") {
            const auto src_opt = element_attr(el, "src");
            if (src_opt.has_value() && !src_opt->empty()) {
                trim_trailing_space_before_newline(extracted_text);
                ensure_newline(extracted_text);
                if (extracted_text.size() + core::kObjectReplacementCharUtf8.size() <= limits.max_text_bytes) {
                    const auto start_byte = static_cast<std::uint32_t>(extracted_text.size());
                    extracted_text.append(core::kObjectReplacementCharUtf8);
                    const auto end_byte = static_cast<std::uint32_t>(extracted_text.size());
                    ensure_newline(extracted_text);

                    if (pending_anns.size() < limits.max_annotations) {
                        core::StandoffAnnotation ann;
                        ann.range = {start_byte, end_byte};
                        ann.kind = core::AnnotationKind::Image;
                        ann.layer = core::AnnotationLayer::Original;
                        ann.tag_name = "img";
                        if (const auto id_opt = element_attr(el, "id"); id_opt.has_value()) {
                            ann.dom_id = std::string(*id_opt);
                        }
                        if (auto resolved = net::resolve_uri(effective_base, *src_opt); resolved.is_ok()) {
                            ann.href = resolved.value().canonical_str(true);
                        } else {
                            ann.href = std::string(*src_opt);
                        }
                        if (const auto alt_opt = element_attr(el, "alt"); alt_opt.has_value() && !alt_opt->empty()) {
                            ann.marker_or_note = std::string(*alt_opt);
                        } else {
                            ann.marker_or_note = std::string(*src_opt);
                        }
                        if (const auto w_opt = element_attr(el, "width"); w_opt.has_value() && !w_opt->empty()) {
                            ann.set_attr("width", std::string(*w_opt));
                        }
                        if (const auto h_opt = element_attr(el, "height"); h_opt.has_value() && !h_opt->empty()) {
                            ann.set_attr("height", std::string(*h_opt));
                        }
                        pending_anns.push_back(std::move(ann));
                    } else if (!warned_anns) {
                        warnings.push_back(IngestWarning::AnnotationLimitReached);
                        warned_anns = true;
                    }
                } else if (!warned_text) {
                    warnings.push_back(IngestWarning::TextLengthLimitReached);
                    warned_text = true;
                }
            }
            continue;
        }

        // <math>: convert MathML subtree into normalized TeX stored in marker_or_note + body text.
        if (tag == "math") {
            const auto display_opt = element_attr(el, "display");
            const bool is_block_math =
                display_opt.has_value() && to_lower_ascii(*display_opt) == "block";
            if (is_block_math) {
                trim_trailing_space_before_newline(extracted_text);
                ensure_newline(extracted_text);
            }
            const std::string tex = mathml_to_tex(node);
            if (!tex.empty()) {
                const auto start_byte = static_cast<std::uint32_t>(extracted_text.size());
                bool hit = false;
                append_normalized_text(extracted_text, tex, true, limits.max_text_bytes, hit);
                if (hit && !warned_text) {
                    warnings.push_back(IngestWarning::TextLengthLimitReached);
                    warned_text = true;
                }
                const auto end_byte = static_cast<std::uint32_t>(extracted_text.size());
                if (is_block_math) {
                    ensure_newline(extracted_text);
                }
                if (pending_anns.size() < limits.max_annotations) {
                    core::StandoffAnnotation ann;
                    ann.range = {start_byte, end_byte};
                    ann.kind = is_block_math ? core::AnnotationKind::MathBlock
                                             : core::AnnotationKind::MathInline;
                    ann.layer = core::AnnotationLayer::Original;
                    ann.tag_name = "math";
                    ann.marker_or_note = tex;
                    if (const auto id_opt = element_attr(el, "id"); id_opt.has_value()) {
                        ann.dom_id = std::string(*id_opt);
                    }
                    pending_anns.push_back(std::move(ann));
                } else if (!warned_anns) {
                    warnings.push_back(IngestWarning::AnnotationLimitReached);
                    warned_anns = true;
                }
            }
            continue;
        }

        const bool block = is_block_tag(tag);
        if (block) {
            trim_trailing_space_before_newline(extracted_text);
            ensure_newline(extracted_text);
        }

        const auto dom_id_opt = element_attr(el, "id");
        const auto class_opt = element_attr(el, "class");
        const auto href_opt = element_attr(el, "href");
        const auto style_opt = element_attr(el, "style");
        const bool is_hidden = element_has_attr(el, "hidden") ||
            (style_opt.has_value() && inline_style_has_display_none(*style_opt));
        const std::vector<std::string> parsed_classes =
            class_opt.has_value() ? split_ws_tokens(*class_opt) : std::vector<std::string>{};

        std::optional<core::AnnotationKind> kind;
        std::uint8_t level = 0;
        std::string marker;
        bool pushed_pre = false;
        bool pushed_list = false;
        bool is_table_cell = false;
        bool populate_math_note = false;
        std::optional<int> cell_colspan;

        if (tag == "h1") { kind = core::AnnotationKind::Heading; level = 1; }
        else if (tag == "h2") { kind = core::AnnotationKind::Heading; level = 2; }
        else if (tag == "h3") { kind = core::AnnotationKind::Heading; level = 3; }
        else if (tag == "h4") { kind = core::AnnotationKind::Heading; level = 4; }
        else if (tag == "h5") { kind = core::AnnotationKind::Heading; level = 5; }
        else if (tag == "h6") { kind = core::AnnotationKind::Heading; level = 6; }
        else if (tag == "p") { kind = core::AnnotationKind::Paragraph; }
        else if (tag == "pre") { kind = core::AnnotationKind::Preformatted; ++pre_depth; pushed_pre = true; }
        else if (tag == "blockquote") { kind = core::AnnotationKind::Blockquote; }
        else if (tag == "table") { kind = core::AnnotationKind::Table; }
        else if (tag == "tr") { kind = core::AnnotationKind::TableRow; }
        else if (tag == "th" || tag == "td") {
            kind = core::AnnotationKind::TableCell;
            level = (tag == "th") ? 1 : 0;
            is_table_cell = true;
            if (const auto cs_opt = element_attr(el, "colspan"); cs_opt.has_value()) {
                const int cs = parse_clamped_colspan(*cs_opt);
                if (cs > 1) {
                    cell_colspan = cs;
                }
            }
        } else if (tag == "ul") {
            kind = core::AnnotationKind::List;
            list_stack.push_back(ListState{false, 0});
            pushed_list = true;
            level = static_cast<std::uint8_t>(std::min<std::size_t>(list_stack.size(), 8));
        } else if (tag == "ol") {
            kind = core::AnnotationKind::List;
            list_stack.push_back(ListState{true, 0});
            pushed_list = true;
            level = static_cast<std::uint8_t>(std::min<std::size_t>(list_stack.size(), 8));
        } else if (tag == "li") {
            kind = core::AnnotationKind::ListItem;
            level = static_cast<std::uint8_t>(std::min<std::size_t>(list_stack.size(), 8));
            if (!list_stack.empty() && list_stack.back().ordered) {
                ++list_stack.back().counter;
                marker = std::to_string(list_stack.back().counter) + ". ";
            } else {
                marker = "\xE2\x80\xA2 "; // UTF-8 bullet "• "
            }
        } else if (tag == "hr") {
            kind = core::AnnotationKind::HorizontalRule;
        } else if (tag == "a" && href_opt.has_value()) {
            kind = core::AnnotationKind::Link;
        } else if (tag == "strong" || tag == "b") {
            kind = core::AnnotationKind::Strong;
        } else if (tag == "em" || tag == "i") {
            kind = core::AnnotationKind::Emphasis;
        } else if (tag == "code") {
            kind = core::AnnotationKind::InlineCode;
        } else if (has_class_token(parsed_classes, "math") ||
                   has_class_token(parsed_classes, "math-inline") ||
                   has_class_token(parsed_classes, "math-block")) {
            const bool is_block_math = block || has_class_token(parsed_classes, "math-block");
            kind = is_block_math ? core::AnnotationKind::MathBlock
                                 : core::AnnotationKind::MathInline;
            populate_math_note = true;
        } else if (is_chrome_tag(tag) || is_hidden || dom_id_opt.has_value() || class_opt.has_value()) {
            kind = core::AnnotationKind::Container;
        }

        DfsFrame exit_frame;
        exit_frame.node = node;
        exit_frame.exiting = true;
        exit_frame.tag_lower = tag;
        exit_frame.pushed_pre = pushed_pre;
        exit_frame.pushed_list = pushed_list;
        exit_frame.is_block = block;
        exit_frame.is_table_cell = is_table_cell;
        exit_frame.populate_math_note_on_exit = populate_math_note;

        if (kind.has_value()) {
            if (pending_anns.size() < limits.max_annotations) {
                core::StandoffAnnotation ann;
                ann.range.start_byte = static_cast<std::uint32_t>(extracted_text.size());
                ann.range.end_byte = ann.range.start_byte;
                ann.kind = *kind;
                ann.layer = core::AnnotationLayer::Original;
                ann.level_or_depth = level;
                ann.hidden = is_hidden;
                ann.preserve_whitespace = (tag == "pre" || tag == "code");
                ann.is_chrome = is_chrome_tag(tag);
                ann.tag_name = tag;
                if (dom_id_opt.has_value()) {
                    ann.dom_id = std::string(*dom_id_opt);
                }
                if (!parsed_classes.empty()) {
                    ann.classes = parsed_classes;
                }
                if (cell_colspan.has_value()) {
                    ann.set_attr("colspan", std::to_string(*cell_colspan));
                }
                if (href_opt.has_value()) {
                    if (auto resolved = net::resolve_uri(effective_base, *href_opt); resolved.is_ok()) {
                        ann.href = resolved.value().canonical_str(true);
                    } else {
                        ann.href = std::string(*href_opt);
                    }
                    ann.style.underline = true;
                }
                if (!marker.empty()) {
                    ann.marker_or_note = std::move(marker);
                }

                exit_frame.created_annotation = true;
                exit_frame.ann_index = pending_anns.size();
                pending_anns.push_back(std::move(ann));
            } else if (!warned_anns) {
                warnings.push_back(IngestWarning::AnnotationLimitReached);
                warned_anns = true;
            }
        }

        stack.push_back(std::move(exit_frame));

        std::vector<lxb_dom_node_t*> kids;
        for (lxb_dom_node_t* c = node->first_child; c != nullptr; c = c->next) {
            kids.push_back(c);
        }
        for (auto it = kids.rbegin(); it != kids.rend(); ++it) {
            stack.push_back(DfsFrame{*it, false, {}, false, 0, false, false, false, false, false});
        }
    }

    if (doc_title.empty()) {
        doc_title = base_uri.canonical_str();
    }

    // Ensure final buffer is guaranteed valid UTF-8
    if (!core::utf8::is_valid(extracted_text)) {
        extracted_text = core::utf8::sanitize(extracted_text);
        warnings.push_back(IngestWarning::LossyReplacementOccurred);
    }

    auto doc_res = core::XanaduDocument::create_immutable_snapshot(
        base_uri.canonical_str(),
        std::move(doc_title),
        core::DocumentOriginKind::WebHtml,
        std::move(extracted_text),
        std::move(buffer_store));
    if (doc_res.is_err()) {
        return make_err(IngestError::CoreFailure);
    }

    auto doc = std::move(doc_res.value());
    for (auto& ann : pending_anns) {
        if (ann.range.end_byte <= doc->byte_length() && ann.range.start_byte <= ann.range.end_byte) {
            (void)doc->add_annotation(std::move(ann));
        }
    }

    IngestOutput out;
    out.document = std::move(doc);
    out.outbound_links = std::move(outbound_links);
    out.inline_scripts = std::move(inline_scripts);
    out.warnings = std::move(warnings);
    return out;
}

} // namespace xanadu::ingest
