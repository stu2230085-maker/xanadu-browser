#pragma once

#include <xanadu/layout/text_measurer.hpp>

#include <cstdint>
#include <string_view>
#include <vector>

namespace xanadu::layout {

struct LineBreakSpan {
    std::uint32_t local_start{0};
    std::uint32_t local_end{0};
    float width_px{0.0f};
};

// Breaks a single logical paragraph line (containing no '\n') into visual wrapped lines respecting
// ASCII word boundaries, CJK character boundaries, and Japanese kinsoku line-start prohibitions.
[[nodiscard]] std::vector<LineBreakSpan> break_line_utf8(
    std::string_view utf8_line,
    FontRole role,
    const TextMeasurer& measurer,
    float max_width_px,
    bool preserve_whitespace = false);

} // namespace xanadu::layout
