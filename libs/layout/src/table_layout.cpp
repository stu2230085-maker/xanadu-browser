#include "table_layout.hpp"

#include <xanadu/layout/line_breaker.hpp>

#include <algorithm>
#include <cmath>
#include <numeric>

namespace xanadu::layout::detail {

namespace {

constexpr std::uint32_t kColText       = 0xE6EDF3FF;
constexpr std::uint32_t kColHeaderText = 0xF0F6FCFF;
constexpr std::uint32_t kColLink       = 0x58A6FFFF;
constexpr std::uint32_t kColHeaderBg   = 0x1F2937CC;
constexpr std::uint32_t kColRowAltBg   = 0x161B2266;
constexpr std::uint32_t kColBorder     = 0x30363DFF;
constexpr std::uint32_t kColHighlight  = 0xE3B34144;
constexpr std::uint32_t kColTransclude = 0x58A6FF28;
constexpr std::uint32_t kColTransBar   = 0x58A6FFAA;

constexpr float kCellPadX = 6.0f;
constexpr float kCellPadY = 4.0f;
constexpr float kMinColWidth = 36.0f;

int parse_colspan(const core::StandoffAnnotation& cell) {
    const auto attr = cell.get_attr("colspan");
    if (!attr.has_value() || attr->empty()) {
        return 1;
    }
    int v = 0;
    for (char c : *attr) {
        if (c >= '0' && c <= '9') {
            v = v * 10 + (c - '0');
            if (v > 16) return 16;
        } else if (v > 0) {
            break;
        }
    }
    return std::clamp(v, 1, 16);
}

bool contains_range(core::LogicalRange outer, core::LogicalRange inner) noexcept {
    return inner.start_byte >= outer.start_byte && inner.end_byte <= outer.end_byte;
}

struct ParsedCell {
    const core::StandoffAnnotation* ann{nullptr};
    bool is_header{false};
    int col_start{0};
    int colspan{1};
    std::string_view text;
    FontRole font{FontRole::Body};
};

struct ParsedRow {
    const core::StandoffAnnotation* ann{nullptr};
    std::vector<ParsedCell> cells;
};

} // namespace

void layout_table(
    const core::StandoffAnnotation& table_ann,
    const std::vector<const core::StandoffAnnotation*>& all_anns,
    const std::string& full_text,
    const std::vector<core::LogicalRange>& transcluded_ranges,
    const TextMeasurer& measurer,
    const LayoutConfig& config,
    float& cursor_y,
    LayoutOutput& out) {

    // Collect rows strictly inside this table
    std::vector<const core::StandoffAnnotation*> row_anns;
    std::vector<const core::StandoffAnnotation*> cell_anns;
    for (const auto* ann : all_anns) {
        if (ann->hidden || !contains_range(table_ann.range, ann->range)) {
            continue;
        }
        if (ann->kind == core::AnnotationKind::TableRow) {
            row_anns.push_back(ann);
        } else if (ann->kind == core::AnnotationKind::TableCell) {
            cell_anns.push_back(ann);
        }
    }

    auto by_start = [](const core::StandoffAnnotation* a, const core::StandoffAnnotation* b) {
        return a->range.start_byte < b->range.start_byte;
    };
    std::sort(row_anns.begin(), row_anns.end(), by_start);
    std::sort(cell_anns.begin(), cell_anns.end(), by_start);

    if (row_anns.empty() || cell_anns.empty()) {
        return;
    }

    // Group cells into rows and assign column indices
    std::vector<ParsedRow> rows;
    rows.reserve(row_anns.size());
    int num_cols = 0;

    for (const auto* row_ann : row_anns) {
        ParsedRow prow;
        prow.ann = row_ann;
        int col_cursor = 0;
        for (const auto* cell_ann : cell_anns) {
            if (!contains_range(row_ann->range, cell_ann->range)) {
                continue;
            }
            ParsedCell pc;
            pc.ann = cell_ann;
            pc.is_header = (cell_ann->level_or_depth == 1);
            pc.col_start = col_cursor;
            pc.colspan = parse_colspan(*cell_ann);
            pc.font = pc.is_header ? FontRole::Bold : FontRole::Body;
            if (cell_ann->range.end_byte <= full_text.size() && !cell_ann->range.empty()) {
                pc.text = std::string_view(full_text.data() + cell_ann->range.start_byte, cell_ann->range.length());
            }
            col_cursor += pc.colspan;
            prow.cells.push_back(pc);
        }
        if (!prow.cells.empty()) {
            num_cols = std::max(num_cols, col_cursor);
            rows.push_back(std::move(prow));
        }
    }

    if (rows.empty() || num_cols <= 0) {
        return;
    }

    const float content_width = std::max(80.0f, config.viewport_width - config.page_padding * 2.0f);

    // Pass 1: Measure intrinsic preferred and minimum column widths
    std::vector<float> pref_w(static_cast<std::size_t>(num_cols), kMinColWidth);
    std::vector<float> min_w(static_cast<std::size_t>(num_cols), kMinColWidth);

    // 1a. Single-column cells first
    for (const auto& row : rows) {
        for (const auto& cell : row.cells) {
            if (cell.colspan != 1 || cell.col_start >= num_cols) continue;
            const float w = measurer.measure_width(cell.font, cell.text) + 2.0f * kCellPadX;
            const auto ci = static_cast<std::size_t>(cell.col_start);
            pref_w[ci] = std::max(pref_w[ci], w);
            min_w[ci] = std::max(min_w[ci], std::min(w, 80.0f));
        }
    }
    // 1b. Multi-column (colspan > 1) cells: distribute deficit evenly across spanned columns
    for (const auto& row : rows) {
        for (const auto& cell : row.cells) {
            if (cell.colspan <= 1) continue;
            const int end_col = std::min(num_cols, cell.col_start + cell.colspan);
            if (end_col <= cell.col_start) continue;
            const float needed = measurer.measure_width(cell.font, cell.text) + 2.0f * kCellPadX;
            float current = 0.0f;
            for (int c = cell.col_start; c < end_col; ++c) {
                current += pref_w[static_cast<std::size_t>(c)];
            }
            if (needed > current) {
                const float add_each = (needed - current) / static_cast<float>(end_col - cell.col_start);
                for (int c = cell.col_start; c < end_col; ++c) {
                    pref_w[static_cast<std::size_t>(c)] += add_each;
                }
            }
        }
    }

    // Solve final column widths fitting within content_width
    std::vector<float> col_widths = pref_w;
    const float sum_pref = std::accumulate(pref_w.begin(), pref_w.end(), 0.0f);
    const float sum_min = std::accumulate(min_w.begin(), min_w.end(), 0.0f);

    if (sum_pref > content_width) {
        if (sum_min >= content_width) {
            // Extreme narrow viewport: scale proportionally from min_w
            const float scale = content_width / std::max(1.0f, sum_min);
            for (int c = 0; c < num_cols; ++c) {
                col_widths[static_cast<std::size_t>(c)] = min_w[static_cast<std::size_t>(c)] * scale;
            }
        } else {
            // Interpolate between min_w and pref_w so sum == content_width
            const float slack = content_width - sum_min;
            const float flex_total = std::max(1.0f, sum_pref - sum_min);
            for (int c = 0; c < num_cols; ++c) {
                const auto ci = static_cast<std::size_t>(c);
                const float flex = std::max(0.0f, pref_w[ci] - min_w[ci]);
                col_widths[ci] = min_w[ci] + slack * (flex / flex_total);
            }
        }
    }

    // Prefix sums for column x offsets
    std::vector<float> col_x(static_cast<std::size_t>(num_cols) + 1, config.page_padding);
    for (int c = 0; c < num_cols; ++c) {
        col_x[static_cast<std::size_t>(c + 1)] =
            col_x[static_cast<std::size_t>(c)] + col_widths[static_cast<std::size_t>(c)];
    }

    // Pass 2: Wrap each cell within its spanned column width, compute row heights, and emit items
    for (std::size_t r_idx = 0; r_idx < rows.size(); ++r_idx) {
        const auto& row = rows[r_idx];
        struct WrappedCell {
            const ParsedCell* cell{nullptr};
            float x{0.0f};
            float w{0.0f};
            float line_h{18.0f};
            std::vector<LineBreakSpan> lines;
        };

        std::vector<WrappedCell> wrapped_cells;
        wrapped_cells.reserve(row.cells.size());
        float row_h = 0.0f;

        for (const auto& cell : row.cells) {
            const int end_col = std::min(num_cols, cell.col_start + cell.colspan);
            if (cell.col_start >= end_col) continue;

            const float cx = col_x[static_cast<std::size_t>(cell.col_start)];
            const float cw = col_x[static_cast<std::size_t>(end_col)] - cx;
            const float inner_w = std::max(16.0f, cw - 2.0f * kCellPadX);
            const FontMetrics fm = measurer.font_metrics(cell.font);

            WrappedCell wc;
            wc.cell = &cell;
            wc.x = cx;
            wc.w = cw;
            wc.line_h = fm.line_height_px;
            if (!cell.text.empty()) {
                wc.lines = break_line_utf8(cell.text, cell.font, measurer, inner_w, false);
            }
            const float cell_h =
                static_cast<float>(std::max<std::size_t>(1, wc.lines.size())) * fm.line_height_px + 2.0f * kCellPadY;
            row_h = std::max(row_h, cell_h);
            wrapped_cells.push_back(std::move(wc));
        }

        // Emit cell backgrounds, borders, and text runs
        for (const auto& wc : wrapped_cells) {
            const Rect cell_rect{wc.x, cursor_y, wc.w, row_h};
            const std::uint32_t bg = wc.cell->is_header
                ? kColHeaderBg
                : ((r_idx % 2 == 1) ? kColRowAltBg : 0U);
            out.decorations.push_back(DecorationItem{cell_rect, bg, kColBorder, 1.0f, false});

            const auto& cell_range = wc.cell->ann->range;
            float line_y = cursor_y + kCellPadY;

            // Check if cell overlaps a Link or Highlight annotation
            const core::StandoffAnnotation* cell_link = nullptr;
            bool cell_highlight = false;
            for (const auto* ann : all_anns) {
                if (!ann->range.overlaps(cell_range)) continue;
                if (ann->kind == core::AnnotationKind::Link && cell_link == nullptr) {
                    cell_link = ann;
                } else if (ann->kind == core::AnnotationKind::UserHighlight) {
                    cell_highlight = true;
                }
            }

            for (const auto& wl : wc.lines) {
                const core::LogicalRange seg{
                    cell_range.start_byte + wl.local_start,
                    cell_range.start_byte + wl.local_end
                };
                if (seg.empty() || seg.end_byte > full_text.size()) {
                    line_y += wc.line_h;
                    continue;
                }
                const std::string seg_text(full_text.data() + seg.start_byte, seg.length());
                const float seg_w = measurer.measure_width(wc.cell->font, seg_text);
                const Rect seg_rect{wc.x + kCellPadX, line_y, seg_w, wc.line_h};

                if (cell_highlight) {
                    out.decorations.push_back(DecorationItem{seg_rect, kColHighlight, 0, 0.0f, false});
                }
                for (const auto& tr : transcluded_ranges) {
                    if (tr.overlaps(seg)) {
                        out.decorations.push_back(DecorationItem{seg_rect, kColTransclude, kColTransBar, 1.0f, true});
                        break;
                    }
                }

                out.span_rects.add_entry(SpanRectMap::Entry{seg, seg_rect, wc.cell->font, seg_text});

                TextRunItem run;
                run.doc_rect = seg_rect;
                run.logical_range = seg;
                run.text = seg_text;
                run.font_role = wc.cell->font;
                run.rgba_color = cell_link != nullptr
                    ? kColLink
                    : (wc.cell->is_header ? kColHeaderText : kColText);
                run.underline = (cell_link != nullptr);
                if (cell_link != nullptr) {
                    run.link_annotation_id = cell_link->id;
                    run.href = cell_link->href;
                }
                out.text_runs.push_back(std::move(run));

                line_y += wc.line_h;
            }
        }

        cursor_y += row_h;
    }

    cursor_y += config.paragraph_gap;
}

} // namespace xanadu::layout::detail
