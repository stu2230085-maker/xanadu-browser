#pragma once

#include <xanadu/core/span.hpp>
#include <xanadu/layout/layout_engine.hpp>

#include <string_view>

namespace xanadu::layout::detail {

struct MathBoxMetrics {
    float width{0.0f};
    float ascent{0.0f};
    float descent{0.0f};

    [[nodiscard]] float height() const noexcept { return ascent + descent; }
};

// Headless recursive-descent mini-TeX box renderer supporting:
// \frac{num}{den}, ^{sup}, _{sub}, \sqrt{expr}, \sum, \int, \prod, Greek letters, and operators.
// Emits TextRunItem + DecorationItem (fraction bars, radical overbar, optional block frame)
// and registers a SpanRectMap entry covering logical_range.
MathBoxMetrics layout_math_expression(
    std::string_view tex,
    core::LogicalRange logical_range,
    float origin_x,
    float top_y,
    float max_width,
    const TextMeasurer& measurer,
    LayoutOutput& out,
    bool is_block);

} // namespace xanadu::layout::detail
