#pragma once

#include <xanadu/core/annotation.hpp>
#include <xanadu/layout/layout_engine.hpp>

#include <string>
#include <vector>

namespace xanadu::layout::detail {

// 2-pass headless HTML <table> layout solver supporting <th>/<td>, colspan (1..16),
// wrapped cell text, grid borders, header tinting, and exact SpanRectMap registration.
void layout_table(
    const core::StandoffAnnotation& table_ann,
    const std::vector<const core::StandoffAnnotation*>& all_anns,
    const std::string& full_text,
    const std::vector<core::LogicalRange>& transcluded_ranges,
    const TextMeasurer& measurer,
    const LayoutConfig& config,
    float& cursor_y,
    LayoutOutput& out);

} // namespace xanadu::layout::detail
