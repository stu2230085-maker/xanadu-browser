#include "bridge_renderer.hpp"

#include <xanadu/layout/bridge_geometry.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

namespace xanadu::ui {

namespace {

bool point_in_rect(const ImVec2& p, float x0, float y0, float x1, float y1) noexcept {
    return p.x >= x0 && p.x <= x1 && p.y >= y0 && p.y <= y1;
}

void draw_colored_ribbon(
    ImDrawList* dl,
    const layout::BridgeRibbonVisual& vis,
    ImU32 fill_col,
    ImU32 stroke_col,
    bool hovered,
    engine::TabState& left_tab,
    engine::TabState& right_tab) {

    const float pin_w = 6.0f;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const bool clicked = ImGui::IsMouseClicked(ImGuiMouseButton_Left);

    const float lx0 = vis.left_x - pin_w;
    const float lx1 = vis.left_x;
    dl->AddRectFilled(ImVec2(lx0, vis.left_y0), ImVec2(lx1, vis.left_y1), stroke_col, 2.0f);
    if (vis.left_state != layout::EndpointPinState::Visible &&
        point_in_rect(mouse, lx0 - 4.0f, vis.left_y0 - 4.0f, lx1 + 4.0f, vis.left_y1 + 4.0f)) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (clicked) {
            left_tab.pending_scroll_target_y = std::max(0.0f, vis.target_left_doc_y - 40.0f);
        }
    }

    const float rx0 = vis.right_x;
    const float rx1 = vis.right_x + pin_w;
    dl->AddRectFilled(ImVec2(rx0, vis.right_y0), ImVec2(rx1, vis.right_y1), stroke_col, 2.0f);
    if (vis.right_state != layout::EndpointPinState::Visible &&
        point_in_rect(mouse, rx0 - 4.0f, vis.right_y0 - 4.0f, rx1 + 4.0f, vis.right_y1 + 4.0f)) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (clicked) {
            right_tab.pending_scroll_target_y = std::max(0.0f, vis.target_right_doc_y - 40.0f);
        }
    }

    if (!vis.draw_cross_curve) return;

    const auto quads = layout::tessellate_bridge_ribbon(vis, 24);
    for (const auto& q : quads) {
        dl->AddQuadFilled(
            ImVec2(q.x0, q.y0), ImVec2(q.x1, q.y1),
            ImVec2(q.x2, q.y2), ImVec2(q.x3, q.y3),
            fill_col);
    }

    const float dx = vis.right_x - vis.left_x;
    const float handle = std::max(24.0f, std::fabs(dx) * 0.45f);
    const float thickness = hovered ? 2.2f : 1.35f;
    dl->AddBezierCubic(
        ImVec2(vis.left_x, vis.left_y0), ImVec2(vis.left_x + handle, vis.left_y0),
        ImVec2(vis.right_x - handle, vis.right_y0), ImVec2(vis.right_x, vis.right_y0),
        stroke_col, thickness, 24);
    dl->AddBezierCubic(
        ImVec2(vis.left_x, vis.left_y1), ImVec2(vis.left_x + handle, vis.left_y1),
        ImVec2(vis.right_x - handle, vis.right_y1), ImVec2(vis.right_x, vis.right_y1),
        stroke_col, thickness, 24);
}

void draw_single_ribbon(
    ImDrawList* dl,
    const layout::BridgeRibbonVisual& vis,
    bool hovered,
    engine::TabState& left_tab,
    engine::TabState& right_tab) {

    const ImU32 fill_col = (vis.link_type == core::LinkType::Transclusion)
        ? (hovered ? IM_COL32(88, 166, 255, 115) : IM_COL32(88, 166, 255, 58))
        : (hovered ? IM_COL32(63, 185, 132, 110) : IM_COL32(63, 185, 132, 52));
    const ImU32 stroke_col = (vis.link_type == core::LinkType::Transclusion)
        ? (hovered ? IM_COL32(140, 210, 255, 240) : IM_COL32(88, 166, 255, 185))
        : (hovered ? IM_COL32(110, 235, 175, 240) : IM_COL32(63, 185, 132, 175));
    draw_colored_ribbon(dl, vis, fill_col, stroke_col, hovered, left_tab, right_tab);
}

} // namespace

void BridgeRenderer::render_bridges(
    std::vector<engine::PaneModel>& panes,
    const core::LinkStore& link_store,
    const layout::TextMeasurer& measurer,
    const ImVec2& canvas_min,
    const ImVec2& canvas_max,
    const std::optional<versioning::DocumentDiffResult>& active_diff) const {

    if (panes.size() < 2) return;

    ImDrawList* dl = ImGui::GetForegroundDrawList();
    dl->PushClipRect(canvas_min, canvas_max, true);
    const ImVec2 mouse = ImGui::GetIO().MousePos;

    for (std::size_t i = 0; i + 1 < panes.size(); ++i) {
        auto* left = panes[i].active_tab();
        auto* right = panes[i + 1].active_tab();
        if (left == nullptr || right == nullptr || !left->document || !right->document) {
            continue;
        }

        struct PendingPair {
            std::vector<layout::Rect> left_rects;
            std::vector<layout::Rect> right_rects;
            core::LinkType type;
        };
        std::vector<PendingPair> pairs;

        {
            std::uint32_t r_cursor = 0;
            for (const auto& p : right->document->piece_table().pieces()) {
                if (p.source == core::BufferSource::ExternalTransclusion && p.byte_length > 0) {
                    const core::SpanRef origin{p.origin_doc_id, p.byte_offset, p.byte_length};
                    auto l_rects = left->layout_cache.span_rects.rects_for_origin_span(*left->document, origin, measurer);
                    if (!l_rects.empty()) {
                        auto r_rects = right->layout_cache.span_rects.rects_for_logical_range(
                            core::LogicalRange{r_cursor, r_cursor + p.byte_length}, measurer);
                        if (!r_rects.empty()) {
                            pairs.push_back(PendingPair{std::move(l_rects), std::move(r_rects), core::LinkType::Transclusion});
                        }
                    }
                }
                r_cursor += p.byte_length;
            }
        }
        {
            std::uint32_t l_cursor = 0;
            for (const auto& p : left->document->piece_table().pieces()) {
                if (p.source == core::BufferSource::ExternalTransclusion && p.byte_length > 0) {
                    const core::SpanRef origin{p.origin_doc_id, p.byte_offset, p.byte_length};
                    auto r_rects = right->layout_cache.span_rects.rects_for_origin_span(*right->document, origin, measurer);
                    if (!r_rects.empty()) {
                        auto l_rects = left->layout_cache.span_rects.rects_for_logical_range(
                            core::LogicalRange{l_cursor, l_cursor + p.byte_length}, measurer);
                        if (!l_rects.empty()) {
                            pairs.push_back(PendingPair{std::move(l_rects), std::move(r_rects), core::LinkType::Transclusion});
                        }
                    }
                }
                l_cursor += p.byte_length;
            }
        }

        if (auto fwd = link_store.get_forward_links(left->document->id()); fwd.is_ok()) {
            for (const auto& rec : fwd.value()) {
                if (rec.type == core::LinkType::Transclusion) continue;
                if (rec.target.doc_id == right->document->id() ||
                    rec.target.doc_id.value == right->document->canonical_uri()) {
                    auto l_rects = left->layout_cache.span_rects.rects_for_logical_range(
                        core::LogicalRange{rec.source.byte_offset, rec.source.end_offset()}, measurer);
                    auto r_rects = right->layout_cache.span_rects.rects_for_logical_range(
                        core::LogicalRange{rec.target.byte_offset, std::max(rec.target.end_offset(), 1U)}, measurer);
                    if (!l_rects.empty() && !r_rects.empty()) {
                        pairs.push_back(PendingPair{std::move(l_rects), std::move(r_rects), rec.type});
                    }
                }
            }
        }

        // Rectangular image transclusions (Right transcludes cropped region from Left)
        for (const auto& r_img : right->layout_cache.images) {
            if (!r_img.transclusion_source.has_value()) continue;
            if (r_img.transclusion_source->origin_doc_id != left->document->id()) continue;
            for (const auto& l_img : left->layout_cache.images) {
                if (l_img.image_uri == r_img.transclusion_source->image_uri) {
                    const layout::Rect crop_rect =
                        layout::project_image_crop_rect(l_img.doc_rect, r_img.transclusion_source->crop);
                    pairs.push_back(PendingPair{{crop_rect}, {r_img.doc_rect}, core::LinkType::Transclusion});
                    break;
                }
            }
        }
        // Symmetrically: Left transcludes cropped region from Right
        for (const auto& l_img : left->layout_cache.images) {
            if (!l_img.transclusion_source.has_value()) continue;
            if (l_img.transclusion_source->origin_doc_id != right->document->id()) continue;
            for (const auto& r_img : right->layout_cache.images) {
                if (r_img.image_uri == l_img.transclusion_source->image_uri) {
                    const layout::Rect crop_rect =
                        layout::project_image_crop_rect(r_img.doc_rect, l_img.transclusion_source->crop);
                    pairs.push_back(PendingPair{{l_img.doc_rect}, {crop_rect}, core::LinkType::Transclusion});
                    break;
                }
            }
        }

        for (const auto& pair : pairs) {
            auto vis = layout::compute_bridge_ribbon(
                pair.left_rects, left->viewport_geom,
                pair.right_rects, right->viewport_geom,
                pair.type, false);

            const bool hovered =
                point_in_rect(mouse, vis.left_x - 16.0f, vis.left_y0 - 4.0f, vis.left_x + 12.0f, vis.left_y1 + 4.0f) ||
                point_in_rect(mouse, vis.right_x - 12.0f, vis.right_y0 - 4.0f, vis.right_x + 16.0f, vis.right_y1 + 4.0f);

            draw_single_ribbon(dl, vis, hovered, *left, *right);
        }

        // Render Time-Travel Diff ribbons when left=old_doc and right=new_doc
        if (active_diff.has_value() &&
            left->document->id() == active_diff->old_doc_id &&
            right->document->id() == active_diff->new_doc_id) {
            for (const auto& dlink : active_diff->links) {
                if (dlink.kind == versioning::DiffKind::Moved ||
                    dlink.kind == versioning::DiffKind::Modified) {
                    if (!dlink.old_span.has_value() || !dlink.new_span.has_value()) continue;
                    const auto l_rects = left->layout_cache.span_rects.rects_for_logical_range(
                        core::LogicalRange{dlink.old_span->byte_offset, dlink.old_span->end_offset()}, measurer);
                    const auto r_rects = right->layout_cache.span_rects.rects_for_logical_range(
                        core::LogicalRange{dlink.new_span->byte_offset, dlink.new_span->end_offset()}, measurer);
                    if (l_rects.empty() || r_rects.empty()) continue;

                    const auto vis = layout::compute_bridge_ribbon(
                        l_rects, left->viewport_geom, r_rects, right->viewport_geom,
                        core::LinkType::Transclusion, false);
                    const bool hovered =
                        point_in_rect(mouse, vis.left_x - 16.0f, vis.left_y0 - 4.0f, vis.left_x + 12.0f, vis.left_y1 + 4.0f) ||
                        point_in_rect(mouse, vis.right_x - 12.0f, vis.right_y0 - 4.0f, vis.right_x + 16.0f, vis.right_y1 + 4.0f);

                    const bool is_moved = (dlink.kind == versioning::DiffKind::Moved);
                    const ImU32 fill_col = is_moved
                        ? (hovered ? IM_COL32(240, 180, 41, 130) : IM_COL32(240, 180, 41, 75))
                        : (hovered ? IM_COL32(88, 166, 255, 115) : IM_COL32(88, 166, 255, 62));
                    const ImU32 stroke_col = is_moved
                        ? (hovered ? IM_COL32(255, 212, 96, 250) : IM_COL32(240, 180, 41, 205))
                        : (hovered ? IM_COL32(140, 210, 255, 240) : IM_COL32(88, 166, 255, 190));
                    draw_colored_ribbon(dl, vis, fill_col, stroke_col, hovered, *left, *right);
                } else if (dlink.kind == versioning::DiffKind::Deleted && dlink.old_span.has_value()) {
                    const auto l_rects = left->layout_cache.span_rects.rects_for_logical_range(
                        core::LogicalRange{dlink.old_span->byte_offset, dlink.old_span->end_offset()}, measurer);
                    if (l_rects.empty()) continue;
                    const float y0 = left->viewport_geom.screen_rect.y + l_rects.front().y - left->viewport_geom.scroll_y;
                    const float y1 = left->viewport_geom.screen_rect.y + l_rects.back().bottom() - left->viewport_geom.scroll_y;
                    const float cy0 = std::clamp(y0, left->viewport_geom.screen_rect.y, left->viewport_geom.screen_rect.bottom());
                    const float cy1 = std::clamp(y1, left->viewport_geom.screen_rect.y, left->viewport_geom.screen_rect.bottom());
                    if (cy1 > cy0) {
                        const float rx = left->viewport_geom.screen_rect.right();
                        dl->AddRectFilled(ImVec2(rx - 6.0f, cy0), ImVec2(rx, cy1), IM_COL32(248, 81, 73, 200), 2.0f);
                    }
                } else if (dlink.kind == versioning::DiffKind::Inserted && dlink.new_span.has_value()) {
                    const auto r_rects = right->layout_cache.span_rects.rects_for_logical_range(
                        core::LogicalRange{dlink.new_span->byte_offset, dlink.new_span->end_offset()}, measurer);
                    if (r_rects.empty()) continue;
                    const float y0 = right->viewport_geom.screen_rect.y + r_rects.front().y - right->viewport_geom.scroll_y;
                    const float y1 = right->viewport_geom.screen_rect.y + r_rects.back().bottom() - right->viewport_geom.scroll_y;
                    const float cy0 = std::clamp(y0, right->viewport_geom.screen_rect.y, right->viewport_geom.screen_rect.bottom());
                    const float cy1 = std::clamp(y1, right->viewport_geom.screen_rect.y, right->viewport_geom.screen_rect.bottom());
                    if (cy1 > cy0) {
                        const float lx = right->viewport_geom.screen_rect.x;
                        dl->AddRectFilled(ImVec2(lx, cy0), ImVec2(lx + 6.0f, cy1), IM_COL32(63, 185, 132, 200), 2.0f);
                    }
                }
            }
        }
    }

    dl->PopClipRect();
}

} // namespace xanadu::ui
