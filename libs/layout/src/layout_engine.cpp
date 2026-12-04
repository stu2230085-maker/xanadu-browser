#include <xanadu/layout/layout_engine.hpp>

#include <xanadu/foundation/utf8.hpp>
#include <xanadu/layout/line_breaker.hpp>
#include "math_layout.hpp"
#include "table_layout.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace xanadu::layout {

namespace {

constexpr std::uint32_t kColText       = 0xE6EDF3FF;
constexpr std::uint32_t kColHeading    = 0xF0F6FCFF;
constexpr std::uint32_t kColLink       = 0x58A6FFFF;
constexpr std::uint32_t kColMuted      = 0x8B949EFF;
constexpr std::uint32_t kColCodeText   = 0xA5D6FFFF;
constexpr std::uint32_t kColCodeBg     = 0x161B22FF;
constexpr std::uint32_t kColQuoteBar   = 0x3FB984CC;
constexpr std::uint32_t kColHighlight  = 0xE3B34144;
constexpr std::uint32_t kColTransclude = 0x58A6FF28;
constexpr std::uint32_t kColTransBar   = 0x58A6FFAA;
constexpr std::uint32_t kColImgBg      = 0x161B22CC;
constexpr std::uint32_t kColImgBorder  = 0x30363DFF;

int parse_positive_int(std::optional<std::string_view> sv) {
    if (!sv.has_value() || sv->empty()) return 0;
    int val = 0;
    for (char c : *sv) {
        if (c >= '0' && c <= '9') {
            val = val * 10 + (c - '0');
            if (val > 8192) return 8192;
        } else if (val > 0) {
            break;
        }
    }
    return val;
}

float parse_float_or(std::optional<std::string_view> sv, float fallback) {
    if (!sv.has_value() || sv->empty()) return fallback;
    std::string tmp(*sv);
    char* end = nullptr;
    const float v = std::strtof(tmp.c_str(), &end);
    if (end == tmp.c_str() || !std::isfinite(v)) return fallback;
    return v;
}

} // namespace

std::vector<Rect> SpanRectMap::rects_for_logical_range(
    core::LogicalRange range,
    const TextMeasurer& measurer) const {

    std::vector<Rect> out;
    if (range.empty()) {
        return out;
    }

    for (const auto& e : entries_) {
        if (!e.logical_range.overlaps(range)) {
            continue;
        }
        const std::uint32_t ov_s = std::max(e.logical_range.start_byte, range.start_byte);
        const std::uint32_t ov_e = std::min(e.logical_range.end_byte, range.end_byte);
        const std::uint32_t rel_s = ov_s - e.logical_range.start_byte;
        const std::uint32_t rel_e = ov_e - e.logical_range.start_byte;

        if (rel_e <= e.text.size()) {
            const float prefix_w = rel_s > 0
                ? measurer.measure_width(e.font_role, std::string_view(e.text).substr(0, rel_s))
                : 0.0f;
            const float slice_w = measurer.measure_width(
                e.font_role, std::string_view(e.text).substr(rel_s, rel_e - rel_s));
            out.push_back(Rect{e.doc_rect.x + prefix_w, e.doc_rect.y, std::max(2.0f, slice_w), e.doc_rect.h});
        } else {
            out.push_back(e.doc_rect);
        }
    }
    return out;
}

std::vector<Rect> SpanRectMap::rects_for_logical_range_coarse(core::LogicalRange range) const {
    std::vector<Rect> out;
    if (range.empty()) {
        return out;
    }
    for (const auto& e : entries_) {
        if (e.logical_range.overlaps(range)) {
            out.push_back(e.doc_rect);
        }
    }
    return out;
}

std::vector<Rect> SpanRectMap::rects_for_origin_span(
    const core::XanaduDocument& doc,
    const core::SpanRef& origin_span,
    const TextMeasurer& measurer) const {

    std::vector<Rect> out;
    const auto located = doc.piece_table().locate_origin_span(origin_span);
    for (const auto& [logical_range, _] : located) {
        auto part = rects_for_logical_range(logical_range, measurer);
        out.insert(out.end(), part.begin(), part.end());
    }
    return out;
}

std::optional<std::uint32_t> SpanRectMap::hit_test_byte_offset(
    float doc_x, float doc_y, const TextMeasurer& measurer) const {

    const Entry* best_entry = nullptr;
    float best_y_dist = 1e9f;

    for (const auto& e : entries_) {
        if (doc_y >= e.doc_rect.y && doc_y <= e.doc_rect.bottom()) {
            if (doc_x >= e.doc_rect.x && doc_x <= e.doc_rect.right()) {
                best_entry = &e;
                best_y_dist = 0.0f;
                break;
            }
            best_entry = &e;
            best_y_dist = 0.0f;
        } else {
            const float dist = (doc_y < e.doc_rect.y) ? (e.doc_rect.y - doc_y) : (doc_y - e.doc_rect.bottom());
            if (dist < best_y_dist) {
                best_y_dist = dist;
                best_entry = &e;
            }
        }
    }

    if (best_entry == nullptr) {
        return std::nullopt;
    }

    if (doc_x <= best_entry->doc_rect.x) {
        return best_entry->logical_range.start_byte;
    }
    if (doc_x >= best_entry->doc_rect.right()) {
        return best_entry->logical_range.end_byte;
    }

    const float rel_x = doc_x - best_entry->doc_rect.x;
    std::size_t pos = 0;
    float prev_w = 0.0f;
    while (pos < best_entry->text.size()) {
        const std::size_t prev_pos = pos;
        (void)core::utf8::decode_next(best_entry->text, pos);
        const float cur_w = measurer.measure_width(best_entry->font_role, std::string_view(best_entry->text).substr(0, pos));
        if (cur_w >= rel_x) {
            const std::size_t chosen = (rel_x - prev_w <= cur_w - rel_x) ? prev_pos : pos;
            return best_entry->logical_range.start_byte + static_cast<std::uint32_t>(chosen);
        }
        prev_w = cur_w;
    }
    return best_entry->logical_range.end_byte;
}

LayoutOutput LayoutEngine::layout_document(
    const core::XanaduDocument& doc,
    const TextMeasurer& measurer,
    const LayoutConfig& config) const {

    LayoutOutput out;
    out.doc_revision = doc.revision();
    out.viewport_width = config.viewport_width;

    const std::string full_text = doc.text_all();
    const auto all_anns = doc.annotations().all_live(config.visible_layer_mask);
    const float content_width = std::max(60.0f, config.viewport_width - config.page_padding * 2.0f);

    float cursor_y = config.page_padding;

    // Collect external transclusion logical ranges so we can draw subtle Xanadu transclusion accents
    std::vector<core::LogicalRange> transcluded_ranges;
    {
        std::uint32_t offset = 0;
        for (const auto& p : doc.piece_table().pieces()) {
            if (p.source == core::BufferSource::ExternalTransclusion && p.byte_length > 0) {
                transcluded_ranges.push_back(core::LogicalRange{offset, offset + p.byte_length});
            }
            offset += p.byte_length;
        }
    }

    // Collect top-level non-hidden Table annotations sorted by start_byte
    std::vector<const core::StandoffAnnotation*> table_anns;
    for (const auto* ann : all_anns) {
        if (ann->kind == core::AnnotationKind::Table && !ann->hidden && !ann->range.empty()) {
            table_anns.push_back(ann);
        }
    }
    std::sort(table_anns.begin(), table_anns.end(),
              [](const core::StandoffAnnotation* a, const core::StandoffAnnotation* b) {
                  return a->range.start_byte < b->range.start_byte;
              });
    std::size_t next_table_idx = 0;

    // Iterate over newline-delimited logical paragraphs
    std::size_t line_start = 0;
    while (line_start <= full_text.size()) {
        // Advance past any tables that already ended before line_start
        while (next_table_idx < table_anns.size() &&
               table_anns[next_table_idx]->range.end_byte <= line_start) {
            ++next_table_idx;
        }
        // If this paragraph starts inside a Table, render the entire Table via 2-pass grid solver
        if (next_table_idx < table_anns.size()) {
            const auto* tbl = table_anns[next_table_idx];
            if (line_start >= tbl->range.start_byte && line_start < tbl->range.end_byte) {
                detail::layout_table(*tbl, all_anns, full_text, transcluded_ranges, measurer, config, cursor_y, out);
                ++next_table_idx;
                line_start = tbl->range.end_byte;
                if (line_start < full_text.size() && full_text[line_start] == '\n') {
                    ++line_start;
                }
                if (line_start > full_text.size()) {
                    break;
                }
                continue;
            }
        }

        std::size_t nl = full_text.find('\n', line_start);
        const bool has_nl = (nl != std::string::npos);
        const std::size_t line_end = has_nl ? nl : full_text.size();

        const core::LogicalRange para_range{
            static_cast<std::uint32_t>(line_start),
            static_cast<std::uint32_t>(line_end)
        };
        const std::string_view para_sv(full_text.data() + line_start, line_end - line_start);

        // Determine block-level properties from annotations overlapping this paragraph
        FontRole block_font = FontRole::Body;
        std::uint32_t block_color = kColText;
        float indent_x = 0.0f;
        bool preserve_ws = false;
        bool compact_margin = false;
        bool is_blockquote = false;
        bool is_pre = false;
        bool is_hidden = false;
        std::string marker;
        std::optional<core::AnnotationId> block_element_id;
        const core::StandoffAnnotation* image_ann = nullptr;
        const core::StandoffAnnotation* math_block_ann = nullptr;
        const core::StandoffAnnotation* math_inline_ann = nullptr;

        std::vector<const core::StandoffAnnotation*> line_anns;
        for (const auto* ann : all_anns) {
            const bool hits = para_range.empty()
                ? (ann->range.start_byte <= para_range.start_byte && para_range.start_byte < ann->range.end_byte)
                : ann->range.overlaps(para_range);
            if (!hits) {
                continue;
            }
            if (ann->hidden || (config.reader_hide_chrome && ann->is_chrome)) {
                is_hidden = true;
            }
            line_anns.push_back(ann);

            if (!block_element_id.has_value() && !ann->dom_id.empty()) {
                block_element_id = ann->id;
            }
            switch (ann->kind) {
                case core::AnnotationKind::Image:
                    if (image_ann == nullptr) image_ann = ann;
                    break;
                case core::AnnotationKind::MathBlock:
                    if (math_block_ann == nullptr) math_block_ann = ann;
                    break;
                case core::AnnotationKind::MathInline:
                    if (math_inline_ann == nullptr) math_inline_ann = ann;
                    break;
                case core::AnnotationKind::Heading:
                    block_color = kColHeading;
                    if (ann->level_or_depth <= 1) block_font = FontRole::Heading1;
                    else if (ann->level_or_depth == 2) block_font = FontRole::Heading2;
                    else block_font = FontRole::Heading3;
                    break;
                case core::AnnotationKind::Preformatted:
                    block_font = FontRole::Monospace;
                    block_color = kColCodeText;
                    preserve_ws = true;
                    is_pre = true;
                    compact_margin = true;
                    break;
                case core::AnnotationKind::Blockquote:
                    is_blockquote = true;
                    indent_x = std::max(indent_x, 16.0f);
                    break;
                case core::AnnotationKind::ListItem:
                    indent_x = std::max(indent_x, 12.0f * static_cast<float>(std::max<std::uint8_t>(1, ann->level_or_depth)));
                    if (marker.empty() && !ann->marker_or_note.empty()) {
                        marker = ann->marker_or_note;
                    }
                    if (ann->preserve_whitespace) {
                        block_font = FontRole::Monospace;
                        preserve_ws = true;
                    }
                    if (ann->compact_margin) {
                        compact_margin = true;
                    }
                    break;
                case core::AnnotationKind::Paragraph:
                    if (ann->preserve_whitespace) {
                        block_font = FontRole::Monospace;
                        preserve_ws = true;
                    }
                    if (ann->compact_margin) {
                        compact_margin = true;
                    }
                    break;
                default:
                    break;
            }
        }

        if (!is_hidden && image_ann != nullptr) {
            const float img_x = config.page_padding + indent_x;
            const float avail_w = std::max(60.0f, content_width - indent_x);

            core::NormalizedRect uv_crop{
                std::clamp(parse_float_or(image_ann->get_attr("crop_x"), 0.0f), 0.0f, 1.0f),
                std::clamp(parse_float_or(image_ann->get_attr("crop_y"), 0.0f), 0.0f, 1.0f),
                1.0f,
                1.0f
            };
            uv_crop.w = std::clamp(parse_float_or(image_ann->get_attr("crop_w"), 1.0f), 0.01f, 1.0f - uv_crop.x);
            uv_crop.h = std::clamp(parse_float_or(image_ann->get_attr("crop_h"), 1.0f), 0.01f, 1.0f - uv_crop.y);

            int nat_w = 0;
            int nat_h = 0;
            if (config.image_size_provider) {
                if (const auto dim = config.image_size_provider(image_ann->href); dim.has_value()) {
                    nat_w = dim->width;
                    nat_h = dim->height;
                }
            }
            if (nat_w <= 0 || nat_h <= 0) {
                nat_w = parse_positive_int(image_ann->get_attr("width"));
                nat_h = parse_positive_int(image_ann->get_attr("height"));
            }
            if (nat_w <= 0 || nat_h <= 0) {
                nat_w = 320;
                nat_h = 180;
            }

            float eff_w = std::max(24.0f, static_cast<float>(nat_w) * uv_crop.w);
            float eff_h = std::max(24.0f, static_cast<float>(nat_h) * uv_crop.h);
            const float max_h = std::max(60.0f, config.max_image_height);
            if (eff_w > avail_w) {
                const float scale = avail_w / eff_w;
                eff_w *= scale;
                eff_h *= scale;
            }
            if (eff_h > max_h) {
                const float scale = max_h / eff_h;
                eff_w *= scale;
                eff_h *= scale;
            }

            const Rect img_rect{img_x, cursor_y, eff_w, eff_h};

            ImageDrawItem item;
            item.doc_rect = img_rect;
            item.logical_range = image_ann->range;
            item.image_uri = image_ann->href;
            item.alt_text = image_ann->marker_or_note;
            item.uv_crop = uv_crop;
            item.annotation_id = image_ann->id;

            const auto origin_doc_opt = image_ann->get_attr("origin_doc_id");
            const bool is_transcluded_img = origin_doc_opt.has_value() && !origin_doc_opt->empty();
            if (is_transcluded_img) {
                item.transclusion_source = core::ImageSpanRef{
                    core::DocumentId{std::string(*origin_doc_opt)},
                    image_ann->href,
                    uv_crop
                };
            }

            out.decorations.push_back(DecorationItem{
                img_rect,
                kColImgBg,
                is_transcluded_img ? kColTransBar : kColImgBorder,
                is_transcluded_img ? 2.0f : 1.0f,
                is_transcluded_img
            });
            out.span_rects.add_entry(SpanRectMap::Entry{
                image_ann->range, img_rect, FontRole::Body, std::string(core::kObjectReplacementCharUtf8)
            });
            out.images.push_back(std::move(item));
            cursor_y += eff_h + config.paragraph_gap;
        } else if (!is_hidden && (math_block_ann != nullptr ||
                                  (math_inline_ann != nullptr && math_inline_ann->range == para_range))) {
            const auto* mann = math_block_ann != nullptr ? math_block_ann : math_inline_ann;
            const bool is_block_math = (math_block_ann != nullptr);
            const std::string_view tex = !mann->marker_or_note.empty()
                ? std::string_view(mann->marker_or_note)
                : para_sv;
            const float text_x = config.page_padding + indent_x;
            const float avail_w = std::max(60.0f, content_width - indent_x);
            const auto mb = detail::layout_math_expression(
                tex, mann->range, text_x, cursor_y, avail_w, measurer, out, is_block_math);
            cursor_y += mb.height() + config.paragraph_gap;
        } else if (!is_hidden) {
            const FontMetrics metrics = measurer.font_metrics(block_font);
            const float block_top_y = cursor_y;
            float marker_w = 0.0f;

            if (!marker.empty()) {
                marker_w = measurer.measure_width(block_font, marker);
                TextRunItem mrun;
                mrun.doc_rect = Rect{config.page_padding + indent_x, cursor_y, marker_w, metrics.line_height_px};
                mrun.logical_range = core::LogicalRange{para_range.start_byte, para_range.start_byte};
                mrun.text = marker;
                mrun.font_role = block_font;
                mrun.rgba_color = kColMuted;
                mrun.is_marker = true;
                out.text_runs.push_back(std::move(mrun));
            }

            const float text_x = config.page_padding + indent_x + marker_w;
            const float avail_w = std::max(40.0f, content_width - indent_x - marker_w);

            if (para_sv.empty()) {
                if (has_nl && !compact_margin) {
                    cursor_y += metrics.line_height_px * 0.5f;
                }
            } else {
                const auto wrapped = break_line_utf8(para_sv, block_font, measurer, avail_w, preserve_ws);
                for (const auto& wline : wrapped) {
                    const std::uint32_t abs_s = para_range.start_byte + wline.local_start;
                    const std::uint32_t abs_e = para_range.start_byte + wline.local_end;

                    // Split visual line at inline annotation boundaries (Link, Strong, Emphasis, InlineCode, UserHighlight)
                    std::vector<std::uint32_t> split_pts = {abs_s, abs_e};
                    for (const auto* ann : line_anns) {
                        if (ann->kind == core::AnnotationKind::Link ||
                            ann->kind == core::AnnotationKind::Strong ||
                            ann->kind == core::AnnotationKind::Emphasis ||
                            ann->kind == core::AnnotationKind::InlineCode ||
                            ann->kind == core::AnnotationKind::UserHighlight) {
                            if (ann->range.start_byte > abs_s && ann->range.start_byte < abs_e) {
                                split_pts.push_back(ann->range.start_byte);
                            }
                            if (ann->range.end_byte > abs_s && ann->range.end_byte < abs_e) {
                                split_pts.push_back(ann->range.end_byte);
                            }
                        }
                    }
                    for (const auto& tr : transcluded_ranges) {
                        if (tr.start_byte > abs_s && tr.start_byte < abs_e) split_pts.push_back(tr.start_byte);
                        if (tr.end_byte > abs_s && tr.end_byte < abs_e) split_pts.push_back(tr.end_byte);
                    }

                    std::sort(split_pts.begin(), split_pts.end());
                    split_pts.erase(std::unique(split_pts.begin(), split_pts.end()), split_pts.end());

                    float run_x = text_x;
                    for (std::size_t i = 0; i + 1 < split_pts.size(); ++i) {
                        const core::LogicalRange seg{split_pts[i], split_pts[i + 1]};
                        if (seg.empty()) {
                            continue;
                        }
                        const std::string seg_text(full_text.data() + seg.start_byte, seg.length());

                        FontRole seg_font = block_font;
                        std::uint32_t seg_color = block_color;
                        bool seg_underline = false;
                        bool seg_highlight = false;
                        std::optional<core::AnnotationId> seg_link_id;
                        std::optional<core::AnnotationId> seg_elem_id = block_element_id;
                        std::string seg_href;

                        for (const auto* ann : line_anns) {
                            if (!ann->range.overlaps(seg)) {
                                continue;
                            }
                            if (!ann->dom_id.empty()) {
                                seg_elem_id = ann->id;
                            }
                            if (ann->kind == core::AnnotationKind::Link) {
                                seg_color = kColLink;
                                seg_underline = true;
                                seg_link_id = ann->id;
                                seg_href = ann->href;
                            } else if (ann->kind == core::AnnotationKind::Strong && seg_font == FontRole::Body) {
                                seg_font = FontRole::Bold;
                            } else if (ann->kind == core::AnnotationKind::Emphasis && seg_font == FontRole::Body) {
                                seg_font = FontRole::Italic;
                            } else if (ann->kind == core::AnnotationKind::InlineCode) {
                                seg_font = FontRole::Monospace;
                                seg_color = kColCodeText;
                            } else if (ann->kind == core::AnnotationKind::UserHighlight) {
                                seg_highlight = true;
                            }
                        }

                        bool is_transcluded = false;
                        for (const auto& tr : transcluded_ranges) {
                            if (tr.overlaps(seg)) {
                                is_transcluded = true;
                                break;
                            }
                        }

                        const float seg_w = measurer.measure_width(seg_font, seg_text);
                        const Rect seg_rect{run_x, cursor_y, seg_w, metrics.line_height_px};

                        if (seg_highlight) {
                            out.decorations.push_back(DecorationItem{seg_rect, kColHighlight, 0, 0.0f, false});
                        }
                        if (is_transcluded) {
                            out.decorations.push_back(DecorationItem{seg_rect, kColTransclude, kColTransBar, 1.0f, true});
                        }

                        out.span_rects.add_entry(SpanRectMap::Entry{seg, seg_rect, seg_font, seg_text});

                        TextRunItem run;
                        run.doc_rect = seg_rect;
                        run.logical_range = seg;
                        run.text = seg_text;
                        run.font_role = seg_font;
                        run.rgba_color = seg_color;
                        run.underline = seg_underline;
                        run.link_annotation_id = seg_link_id;
                        run.element_annotation_id = seg_elem_id;
                        run.href = std::move(seg_href);
                        out.text_runs.push_back(std::move(run));

                        run_x += seg_w;
                    }
                    cursor_y += metrics.line_height_px;
                }
            }

            if (is_pre && cursor_y > block_top_y) {
                out.decorations.push_back(DecorationItem{
                    Rect{config.page_padding + indent_x - 4.0f, block_top_y - 2.0f, content_width - indent_x + 8.0f, (cursor_y - block_top_y) + 4.0f},
                    kColCodeBg, 0x30363DFF, 1.0f, false
                });
            }
            if (is_blockquote && cursor_y > block_top_y) {
                out.decorations.push_back(DecorationItem{
                    Rect{config.page_padding + 4.0f, block_top_y, 3.0f, cursor_y - block_top_y},
                    kColQuoteBar, 0, 0.0f, true
                });
            }

            if (!compact_margin) {
                cursor_y += config.paragraph_gap;
            }
        }

        if (!has_nl) {
            break;
        }
        line_start = nl + 1;
    }

    out.total_height = cursor_y + config.page_padding;
    return out;
}

} // namespace xanadu::layout
