#pragma once

#include "layout/text_measurer.hpp"

#include <imgui.h>

#include <string>

namespace xanadu::ui {

class FontManager final : public layout::TextMeasurer {
public:
    // Loads a Japanese-capable TTF/TTC font (bundled Noto Sans JP -> Windows Yu Gothic/Meiryo -> Linux Noto CJK)
    // and falls back gracefully to ImGui's built-in font if none is installed.
    void load_fonts();

    [[nodiscard]] ImFont* font_for_role(layout::FontRole role) const noexcept;
    [[nodiscard]] float font_size_for_role(layout::FontRole role) const noexcept;

    [[nodiscard]] layout::FontMetrics font_metrics(layout::FontRole role) const noexcept override;
    [[nodiscard]] float measure_width(layout::FontRole role, std::string_view utf8_text) const noexcept override;

    [[nodiscard]] const std::string& loaded_font_path() const noexcept { return loaded_font_path_; }

private:
    ImFont* body_font_{nullptr};
    ImFont* mono_font_{nullptr};
    std::string loaded_font_path_;
};

} // namespace xanadu::ui
