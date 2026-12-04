#include "ui/font_manager.hpp"

#include <filesystem>
#include <vector>

namespace xanadu::ui {

void FontManager::load_fonts() {
    ImGuiIO& io = ImGui::GetIO();

    const std::vector<const char*> candidate_fonts = {
        "assets/fonts/NotoSansJP-Regular.ttf",
        "assets/fonts/NotoSansJP-Regular.otf",
#if defined(_WIN32)
        "C:/Windows/Fonts/YuGothM.ttc",
        "C:/Windows/Fonts/meiryo.ttc",
        "C:/Windows/Fonts/msgothic.ttc",
        "C:/Windows/Fonts/segoeui.ttf",
#else
        "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/truetype/noto/NotoSansJP-Regular.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
#endif
    };

    for (const char* path : candidate_fonts) {
        std::error_code ec;
        if (std::filesystem::exists(path, ec)) {
            ImFontConfig cfg;
            cfg.OversampleH = 2;
            cfg.OversampleV = 1;
            // Dear ImGui 1.92+ dynamic font atlas automatically rasterizes CJK glyphs on demand without fixed glyph ranges
            body_font_ = io.Fonts->AddFontFromFileTTF(path, 16.0f, &cfg);
            if (body_font_ != nullptr) {
                loaded_font_path_ = path;
                break;
            }
        }
    }

    if (body_font_ == nullptr) {
        body_font_ = io.Fonts->AddFontDefault();
        loaded_font_path_ = "(ImGui default)";
    }

    const std::vector<const char*> mono_candidates = {
#if defined(_WIN32)
        "C:/Windows/Fonts/consola.ttf",
        "C:/Windows/Fonts/msgothic.ttc",
#else
        "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
        "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
#endif
    };
    for (const char* path : mono_candidates) {
        std::error_code ec;
        if (std::filesystem::exists(path, ec)) {
            mono_font_ = io.Fonts->AddFontFromFileTTF(path, 14.0f);
            if (mono_font_ != nullptr) {
                break;
            }
        }
    }
    if (mono_font_ == nullptr) {
        mono_font_ = body_font_;
    }
}

ImFont* FontManager::font_for_role(layout::FontRole role) const noexcept {
    if (role == layout::FontRole::Monospace && mono_font_ != nullptr) {
        return mono_font_;
    }
    return body_font_ != nullptr ? body_font_ : ImGui::GetFont();
}

float FontManager::font_size_for_role(layout::FontRole role) const noexcept {
    switch (role) {
        case layout::FontRole::Heading1:  return 26.0f;
        case layout::FontRole::Heading2:  return 21.0f;
        case layout::FontRole::Heading3:  return 18.0f;
        case layout::FontRole::Monospace: return 14.0f;
        case layout::FontRole::UiSmall:   return 13.0f;
        case layout::FontRole::Body:
        case layout::FontRole::Bold:
        case layout::FontRole::Italic:
        default:                          return 16.0f;
    }
}

layout::FontMetrics FontManager::font_metrics(layout::FontRole role) const noexcept {
    const float sz = font_size_for_role(role);
    return layout::FontMetrics{sz, sz * 1.4f, sz * 0.9f};
}

float FontManager::measure_width(layout::FontRole role, std::string_view utf8_text) const noexcept {
    if (utf8_text.empty()) {
        return 0.0f;
    }
    ImFont* f = font_for_role(role);
    if (f == nullptr) {
        return static_cast<float>(utf8_text.size()) * 8.0f;
    }
    const float sz = font_size_for_role(role);
    const ImVec2 dims = f->CalcTextSizeA(sz, 1e6f, 0.0f, utf8_text.data(), utf8_text.data() + utf8_text.size());
    return dims.x;
}

} // namespace xanadu::ui
