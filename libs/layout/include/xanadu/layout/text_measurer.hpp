#pragma once

#include <xanadu/foundation/utf8.hpp>

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace xanadu::layout {

enum class FontRole : std::uint8_t {
    Body = 0,
    Bold,
    Italic,
    Heading1,
    Heading2,
    Heading3,
    Monospace,
    UiSmall
};

struct FontMetrics {
    float font_size_px{16.0f};
    float line_height_px{22.0f};
    float baseline_px{15.0f};
};

// Pure headless text measurement abstraction (implemented by FixedWidthTextMeasurer in unit tests
// and ImGuiTextMeasurer in Layer 6 UI).
class TextMeasurer {
public:
    virtual ~TextMeasurer() = default;

    [[nodiscard]] virtual FontMetrics font_metrics(FontRole role) const noexcept = 0;
    [[nodiscard]] virtual float measure_width(FontRole role, std::string_view utf8_text) const noexcept = 0;
};

// Deterministic headless measurer for offline unit tests (ASCII=half-width, non-ASCII/CJK=full-width).
class FixedWidthTextMeasurer final : public TextMeasurer {
public:
    [[nodiscard]] FontMetrics font_metrics(FontRole role) const noexcept override {
        switch (role) {
            case FontRole::Heading1:  return {26.0f, 34.0f, 22.0f};
            case FontRole::Heading2:  return {21.0f, 28.0f, 18.0f};
            case FontRole::Heading3:  return {18.0f, 24.0f, 16.0f};
            case FontRole::Monospace: return {14.0f, 20.0f, 13.0f};
            case FontRole::UiSmall:   return {13.0f, 18.0f, 12.0f};
            case FontRole::Body:
            case FontRole::Bold:
            case FontRole::Italic:
            default:                  return {16.0f, 22.0f, 15.0f};
        }
    }

    [[nodiscard]] float measure_width(FontRole role, std::string_view utf8_text) const noexcept override {
        const float half_w = font_metrics(role).font_size_px * 0.5f;
        float total = 0.0f;
        std::size_t pos = 0;
        while (pos < utf8_text.size()) {
            const char32_t cp = core::utf8::decode_next(utf8_text, pos);
            if (cp == U'\n' || cp == U'\r') {
                continue;
            }
            if (cp == U'\t') {
                total += half_w * 4.0f;
            } else if (cp <= 0x7F) {
                total += half_w;
            } else {
                total += half_w * 2.0f;
            }
        }
        return total;
    }
};

} // namespace xanadu::layout
