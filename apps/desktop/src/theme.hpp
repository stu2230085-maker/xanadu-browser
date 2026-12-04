#pragma once

#include <xanadu/net/uri.hpp>

#include <imgui.h>

#include <cstdint>

namespace xanadu::ui {

[[nodiscard]] inline ImU32 rgba_to_imu32(std::uint32_t rgba) noexcept {
    const auto r = static_cast<std::uint8_t>((rgba >> 24) & 0xFFU);
    const auto g = static_cast<std::uint8_t>((rgba >> 16) & 0xFFU);
    const auto b = static_cast<std::uint8_t>((rgba >> 8) & 0xFFU);
    const auto a = static_cast<std::uint8_t>(rgba & 0xFFU);
    return IM_COL32(r, g, b, a);
}

struct ProtocolBadgeStyle {
    const char* label;
    ImVec4 bg;
    ImVec4 fg;
};

[[nodiscard]] inline ProtocolBadgeStyle badge_for_uri(const net::ParsedUri& uri) noexcept {
    if (uri.host.ends_with(".onion") || uri.host == "onion") {
        return {"ONION", ImVec4(0.38f, 0.16f, 0.56f, 1.0f), ImVec4(0.95f, 0.88f, 1.00f, 1.0f)}; // Violet
    }
    switch (uri.scheme) {
        case net::Scheme::Https:
        case net::Scheme::Http:
            return {"HTTPS", ImVec4(0.14f, 0.45f, 0.34f, 1.0f), ImVec4(0.85f, 1.00f, 0.93f, 1.0f)}; // Mint
        case net::Scheme::Gopher:
        case net::Scheme::Gophers:
            return {"GOPHER", ImVec4(0.55f, 0.39f, 0.10f, 1.0f), ImVec4(1.00f, 0.95f, 0.80f, 1.0f)}; // Amber
        case net::Scheme::Gemini:
            return {"GEMINI", ImVec4(0.14f, 0.42f, 0.52f, 1.0f), ImVec4(0.84f, 0.98f, 1.00f, 1.0f)}; // Deep Teal
        case net::Scheme::Xanadu:
            return {"XANADU", ImVec4(0.12f, 0.38f, 0.62f, 1.0f), ImVec4(0.86f, 0.96f, 1.00f, 1.0f)}; // Cyan
        case net::Scheme::File:
        default:
            return {"FILE", ImVec4(0.28f, 0.31f, 0.36f, 1.0f), ImVec4(0.90f, 0.93f, 0.96f, 1.0f)};
    }
}

inline void apply_xanadu_dark_theme() {
    ImGui::StyleColorsDark();
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 4.0f;
    style.FrameRounding = 4.0f;
    style.TabRounding = 4.0f;
    style.ScrollbarRounding = 6.0f;
    style.WindowBorderSize = 1.0f;
    style.FramePadding = ImVec2(8.0f, 5.0f);
    style.ItemSpacing = ImVec2(8.0f, 6.0f);

    ImVec4* c = style.Colors;
    c[ImGuiCol_WindowBg]         = ImVec4(0.055f, 0.067f, 0.086f, 1.00f);
    c[ImGuiCol_ChildBg]          = ImVec4(0.070f, 0.086f, 0.110f, 1.00f);
    c[ImGuiCol_Border]           = ImVec4(0.188f, 0.212f, 0.243f, 1.00f);
    c[ImGuiCol_FrameBg]          = ImVec4(0.100f, 0.122f, 0.155f, 1.00f);
    c[ImGuiCol_FrameBgHovered]   = ImVec4(0.145f, 0.175f, 0.220f, 1.00f);
    c[ImGuiCol_TitleBg]          = ImVec4(0.055f, 0.067f, 0.086f, 1.00f);
    c[ImGuiCol_TitleBgActive]    = ImVec4(0.085f, 0.105f, 0.135f, 1.00f);
    c[ImGuiCol_Button]           = ImVec4(0.140f, 0.175f, 0.225f, 1.00f);
    c[ImGuiCol_ButtonHovered]    = ImVec4(0.200f, 0.260f, 0.340f, 1.00f);
    c[ImGuiCol_Text]             = ImVec4(0.902f, 0.929f, 0.953f, 1.00f);
}

} // namespace xanadu::ui
