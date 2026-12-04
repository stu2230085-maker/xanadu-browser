#pragma once

#include <xanadu/core/link_store.hpp>

#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace xanadu::layout {

struct Rect {
    float x{0.0f};
    float y{0.0f};
    float w{0.0f};
    float h{0.0f};

    [[nodiscard]] constexpr float right() const noexcept { return x + w; }
    [[nodiscard]] constexpr float bottom() const noexcept { return y + h; }
    [[nodiscard]] constexpr bool empty() const noexcept { return w <= 0.0f || h <= 0.0f; }
};

enum class EndpointPinState : std::uint8_t {
    Visible = 0,
    PinnedTop = 1,
    PinnedBottom = 2
};

struct PaneViewportGeometry {
    Rect screen_rect;
    float scroll_y{0.0f};
};

struct BridgeRibbonVisual {
    EndpointPinState left_state{EndpointPinState::Visible};
    EndpointPinState right_state{EndpointPinState::Visible};
    bool draw_cross_curve{true}; // Culled when both endpoints are off-screen unless hovered/forced

    // Anchor edge vertical bands in screen coordinates
    float left_x{0.0f};
    float left_y0{0.0f};
    float left_y1{0.0f};

    float right_x{0.0f};
    float right_y0{0.0f};
    float right_y1{0.0f};

    // Document-space scroll targets for click-to-jump on edge pins
    float target_left_doc_y{0.0f};
    float target_right_doc_y{0.0f};

    core::LinkType link_type{core::LinkType::Transclusion};
};

// Computes screen-space anchor bands and off-screen pin clamping for a pair of linked/transcluded spans
// across two independently scrolled panes (left_vp is to the left of right_vp).
[[nodiscard]] BridgeRibbonVisual compute_bridge_ribbon(
    std::span<const Rect> left_doc_rects,
    const PaneViewportGeometry& left_vp,
    std::span<const Rect> right_doc_rects,
    const PaneViewportGeometry& right_vp,
    core::LinkType link_type,
    bool force_show_when_both_offscreen = false) noexcept;

struct RibbonQuad {
    float x0, y0;
    float x1, y1;
    float x2, y2;
    float x3, y3;
};

// Generates a smooth non-self-intersecting strip of quads between top and bottom cubic Bezier curves.
// Avoids concave polygon triangulation artifacts in ImDrawList::PathFillConvex on S-curves.
[[nodiscard]] std::vector<RibbonQuad> tessellate_bridge_ribbon(
    const BridgeRibbonVisual& ribbon,
    int segments = 24);

// Projects a normalized [0,1] rectangular crop region onto a laid-out image document rectangle.
[[nodiscard]] Rect project_image_crop_rect(
    const Rect& image_doc_rect,
    const core::NormalizedRect& crop) noexcept;

} // namespace xanadu::layout
