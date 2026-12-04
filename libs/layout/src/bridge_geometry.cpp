#include <xanadu/layout/bridge_geometry.hpp>

#include <algorithm>
#include <cmath>

namespace xanadu::layout {

namespace {

struct EndpointResult {
    EndpointPinState state{EndpointPinState::Visible};
    float screen_y0{0.0f};
    float screen_y1{0.0f};
    float target_doc_y{0.0f};
};

EndpointResult resolve_endpoint(
    std::span<const Rect> doc_rects,
    const PaneViewportGeometry& vp) noexcept {

    EndpointResult out;
    if (doc_rects.empty()) {
        out.state = EndpointPinState::PinnedTop;
        out.screen_y0 = vp.screen_rect.y + 3.0f;
        out.screen_y1 = vp.screen_rect.y + 6.0f;
        return out;
    }

    float min_doc_y = doc_rects.front().y;
    float max_doc_y = doc_rects.front().bottom();
    for (const auto& r : doc_rects) {
        min_doc_y = std::min(min_doc_y, r.y);
        max_doc_y = std::max(max_doc_y, r.bottom());
    }
    out.target_doc_y = min_doc_y;

    const float sy0 = vp.screen_rect.y + (min_doc_y - vp.scroll_y);
    const float sy1 = vp.screen_rect.y + (max_doc_y - vp.scroll_y);
    const float vp_top = vp.screen_rect.y;
    const float vp_bot = vp.screen_rect.bottom();

    if (sy1 <= vp_top) {
        out.state = EndpointPinState::PinnedTop;
        out.screen_y0 = vp_top + 3.0f;
        out.screen_y1 = std::min(vp_bot, vp_top + 6.0f);
    } else if (sy0 >= vp_bot) {
        out.state = EndpointPinState::PinnedBottom;
        out.screen_y0 = std::max(vp_top, vp_bot - 6.0f);
        out.screen_y1 = vp_bot - 3.0f;
    } else {
        out.state = EndpointPinState::Visible;
        out.screen_y0 = std::clamp(sy0, vp_top, vp_bot);
        out.screen_y1 = std::clamp(sy1, vp_top, vp_bot);
        if (out.screen_y1 - out.screen_y0 < 4.0f) {
            out.screen_y1 = std::min(vp_bot, out.screen_y0 + 4.0f);
        }
    }
    return out;
}

std::pair<float, float> eval_cubic(
    float p0x, float p0y,
    float p1x, float p1y,
    float p2x, float p2y,
    float p3x, float p3y,
    float t) noexcept {
    const float u = 1.0f - t;
    const float b0 = u * u * u;
    const float b1 = 3.0f * u * u * t;
    const float b2 = 3.0f * u * t * t;
    const float b3 = t * t * t;
    return {
        b0 * p0x + b1 * p1x + b2 * p2x + b3 * p3x,
        b0 * p0y + b1 * p1y + b2 * p2y + b3 * p3y
    };
}

} // namespace

BridgeRibbonVisual compute_bridge_ribbon(
    std::span<const Rect> left_doc_rects,
    const PaneViewportGeometry& left_vp,
    std::span<const Rect> right_doc_rects,
    const PaneViewportGeometry& right_vp,
    core::LinkType link_type,
    bool force_show_when_both_offscreen) noexcept {

    const EndpointResult left = resolve_endpoint(left_doc_rects, left_vp);
    const EndpointResult right = resolve_endpoint(right_doc_rects, right_vp);

    BridgeRibbonVisual vis;
    vis.left_state = left.state;
    vis.right_state = right.state;
    vis.left_x = left_vp.screen_rect.right();
    vis.left_y0 = left.screen_y0;
    vis.left_y1 = left.screen_y1;
    vis.right_x = right_vp.screen_rect.x;
    vis.right_y0 = right.screen_y0;
    vis.right_y1 = right.screen_y1;
    vis.target_left_doc_y = left.target_doc_y;
    vis.target_right_doc_y = right.target_doc_y;
    vis.link_type = link_type;

    const bool both_offscreen =
        (left.state != EndpointPinState::Visible) && (right.state != EndpointPinState::Visible);
    vis.draw_cross_curve = !both_offscreen || force_show_when_both_offscreen;
    return vis;
}

std::vector<RibbonQuad> tessellate_bridge_ribbon(const BridgeRibbonVisual& ribbon, int segments) {
    std::vector<RibbonQuad> quads;
    if (!ribbon.draw_cross_curve || segments < 1) {
        return quads;
    }

    const float dx = ribbon.right_x - ribbon.left_x;
    const float handle = std::max(24.0f, std::fabs(dx) * 0.45f);
    const float c1x = ribbon.left_x + handle;
    const float c2x = ribbon.right_x - handle;

    quads.reserve(static_cast<std::size_t>(segments));
    auto prev_top = eval_cubic(ribbon.left_x, ribbon.left_y0, c1x, ribbon.left_y0, c2x, ribbon.right_y0, ribbon.right_x, ribbon.right_y0, 0.0f);
    auto prev_bot = eval_cubic(ribbon.left_x, ribbon.left_y1, c1x, ribbon.left_y1, c2x, ribbon.right_y1, ribbon.right_x, ribbon.right_y1, 0.0f);

    for (int i = 1; i <= segments; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(segments);
        auto cur_top = eval_cubic(ribbon.left_x, ribbon.left_y0, c1x, ribbon.left_y0, c2x, ribbon.right_y0, ribbon.right_x, ribbon.right_y0, t);
        auto cur_bot = eval_cubic(ribbon.left_x, ribbon.left_y1, c1x, ribbon.left_y1, c2x, ribbon.right_y1, ribbon.right_x, ribbon.right_y1, t);
        quads.push_back(RibbonQuad{
            prev_top.first, prev_top.second,
            cur_top.first, cur_top.second,
            cur_bot.first, cur_bot.second,
            prev_bot.first, prev_bot.second
        });
        prev_top = cur_top;
        prev_bot = cur_bot;
    }
    return quads;
}

Rect project_image_crop_rect(
    const Rect& image_doc_rect,
    const core::NormalizedRect& crop) noexcept {
    const float cx = std::clamp(crop.x, 0.0f, 1.0f);
    const float cy = std::clamp(crop.y, 0.0f, 1.0f);
    const float cw = std::clamp(crop.w, 0.0f, 1.0f - cx);
    const float ch = std::clamp(crop.h, 0.0f, 1.0f - cy);
    return Rect{
        image_doc_rect.x + cx * image_doc_rect.w,
        image_doc_rect.y + cy * image_doc_rect.h,
        std::max(2.0f, cw * image_doc_rect.w),
        std::max(2.0f, ch * image_doc_rect.h)
    };
}

} // namespace xanadu::layout
