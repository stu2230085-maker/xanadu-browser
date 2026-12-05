#include "graph_canvas.hpp"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace xanadu::ui {

namespace {

ImU32 node_fill_color(graph::NodeOrigin origin, bool dimmed) noexcept {
    const int alpha = dimmed ? 75 : 235;
    switch (origin) {
        case graph::NodeOrigin::Web:        return IM_COL32(63, 185, 132, alpha);  // Mint
        case graph::NodeOrigin::Gopher:     return IM_COL32(227, 179, 65, alpha);  // Amber
        case graph::NodeOrigin::Gemini:     return IM_COL32(56, 178, 198, alpha);  // Deep Teal
        case graph::NodeOrigin::Onion:      return IM_COL32(163, 113, 247, alpha); // Violet
        case graph::NodeOrigin::XanaduNote: return IM_COL32(88, 166, 255, alpha);  // Cyan
        case graph::NodeOrigin::LocalFile:  return IM_COL32(139, 148, 158, alpha); // Slate
        case graph::NodeOrigin::Unknown:    return IM_COL32(120, 128, 140, alpha);
    }
    return IM_COL32(120, 128, 140, alpha);
}

const char* origin_label(graph::NodeOrigin origin) noexcept {
    switch (origin) {
        case graph::NodeOrigin::Web:        return "HTTPS/WWW";
        case graph::NodeOrigin::Gopher:     return "Gopher";
        case graph::NodeOrigin::Gemini:     return "Gemini";
        case graph::NodeOrigin::Onion:      return ".onion (Tor)";
        case graph::NodeOrigin::XanaduNote: return "xanadu:// Note";
        case graph::NodeOrigin::LocalFile:  return "Local File";
        case graph::NodeOrigin::Unknown:    return "Unknown";
    }
    return "Unknown";
}

ImU32 edge_color(core::LinkType type, bool highlighted, bool dimmed) noexcept {
    const int alpha = highlighted ? 235 : (dimmed ? 32 : 120);
    switch (type) {
        case core::LinkType::Transclusion: return IM_COL32(88, 166, 255, alpha);
        case core::LinkType::UserSpanLink: return IM_COL32(240, 180, 41, alpha);
        case core::LinkType::Hyperlink:    return IM_COL32(63, 185, 132, alpha);
    }
    return IM_COL32(140, 150, 165, alpha);
}

} // namespace

void GraphCanvas::fit_to_view(const graph::KnowledgeGraph& graph, float view_w, float view_h) noexcept {
    if (graph.empty()) {
        pan_x_ = 0.0f;
        pan_y_ = 0.0f;
        zoom_ = 1.0f;
        return;
    }
    const auto b = graph.compute_bounds();
    const float bw = std::max(80.0f, b.width() + 80.0f);
    const float bh = std::max(80.0f, b.height() + 80.0f);
    zoom_ = std::clamp(std::min(view_w / bw, view_h / bh), 0.35f, 2.2f);
    pan_x_ = -b.center_x() * zoom_;
    pan_y_ = -b.center_y() * zoom_;
}

void GraphCanvas::render(
    graph::KnowledgeGraph& graph,
    const OpenUriCallback& on_open_uri,
    const RefreshCallback& on_refresh) {

    // Top control strip inside the graph pane
    if (ImGui::SmallButton("Refresh")) {
        if (on_refresh) {
            on_refresh();
        }
        needs_fit_ = true;
        dragging_node_.reset();
        selected_node_.reset();
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Re-layout")) {
        for (auto& n : graph.nodes_mut()) {
            n.pinned = false;
        }
        graph.init_deterministic_layout();
        (void)graph.solve(120, 0.05f);
        needs_fit_ = true;
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Fit")) {
        needs_fit_ = true;
    }
    ImGui::SameLine();
    ImGui::Checkbox("Physics", &live_physics_);
    ImGui::SameLine();
    ImGui::TextDisabled("Nodes: %zu | Edges: %zu | Zoom: %.0f%%",
        graph.node_count(), graph.edge_count(), static_cast<double>(zoom_ * 100.0f));

    if (selected_node_.has_value() && *selected_node_ < graph.node_count()) {
        ImGui::SameLine();
        if (ImGui::SmallButton("Open Selected") && on_open_uri) {
            on_open_uri(graph.nodes()[*selected_node_].canonical_uri);
        }
    }

    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float canvas_w = std::max(120.0f, avail.x);
    const float canvas_h = std::max(120.0f, avail.y);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImVec2 center(origin.x + canvas_w * 0.5f, origin.y + canvas_h * 0.5f);

    if (needs_fit_) {
        fit_to_view(graph, canvas_w, canvas_h);
        needs_fit_ = false;
    }

    ImGui::InvisibleButton("##XanaduGraphCanvas", ImVec2(canvas_w, canvas_h),
        ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
    const bool canvas_hovered = ImGui::IsItemHovered();
    const ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mouse = io.MousePos;

    auto world_to_screen = [&](float wx, float wy) noexcept -> ImVec2 {
        return ImVec2(center.x + pan_x_ + wx * zoom_, center.y + pan_y_ + wy * zoom_);
    };
    auto screen_to_world = [&](ImVec2 sp) noexcept -> ImVec2 {
        return ImVec2((sp.x - center.x - pan_x_) / zoom_, (sp.y - center.y - pan_y_) / zoom_);
    };

    // Mouse wheel zoom centered on cursor
    if (canvas_hovered && std::fabs(io.MouseWheel) > 0.001f) {
        const ImVec2 before = screen_to_world(mouse);
        const float factor = (io.MouseWheel > 0.0f) ? 1.12f : (1.0f / 1.12f);
        zoom_ = std::clamp(zoom_ * factor, 0.25f, 3.5f);
        pan_x_ = mouse.x - center.x - before.x * zoom_;
        pan_y_ = mouse.y - center.y - before.y * zoom_;
    }

    const ImVec2 mouse_world = screen_to_world(mouse);
    const std::optional<std::size_t> hovered_node = canvas_hovered
        ? graph.hit_test(mouse_world.x, mouse_world.y, 6.0f / zoom_)
        : std::nullopt;

    // Interactions: drag node to pin, right-click node to unpin, double-click to open, drag background to pan
    if (canvas_hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        if (hovered_node.has_value()) {
            dragging_node_ = hovered_node;
            selected_node_ = hovered_node;
            graph.nodes_mut()[*hovered_node].pinned = true;
        } else {
            panning_ = true;
        }
    }
    if (canvas_hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Middle)) {
        panning_ = true;
    }
    if (canvas_hovered && hovered_node.has_value() && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        graph.nodes_mut()[*hovered_node].pinned = false;
    }
    if (canvas_hovered && hovered_node.has_value() &&
        ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && on_open_uri) {
        on_open_uri(graph.nodes()[*hovered_node].canonical_uri);
    }

    if (dragging_node_.has_value()) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left) && *dragging_node_ < graph.node_count()) {
            auto& n = graph.nodes_mut()[*dragging_node_];
            n.x = mouse_world.x;
            n.y = mouse_world.y;
            n.vx = 0.0f;
            n.vy = 0.0f;
            n.pinned = true;
        } else {
            dragging_node_.reset();
        }
    }
    if (panning_) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left) || ImGui::IsMouseDown(ImGuiMouseButton_Middle)) {
            pan_x_ += io.MouseDelta.x;
            pan_y_ += io.MouseDelta.y;
        } else {
            panning_ = false;
        }
    }

    // Gentle live physics when active or dragging (idles at 0% CPU once settled)
    if (live_physics_ && (dragging_node_.has_value() || graph.last_energy() > 0.05f)) {
        (void)graph.step();
    }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(origin, ImVec2(origin.x + canvas_w, origin.y + canvas_h), true);

    // Subtle dark starfield backdrop + grid
    dl->AddRectFilled(origin, ImVec2(origin.x + canvas_w, origin.y + canvas_h), IM_COL32(13, 17, 23, 255));
    const float grid_step = std::max(24.0f, 48.0f * zoom_);
    const float off_x = std::fmod(center.x + pan_x_ - origin.x, grid_step);
    const float off_y = std::fmod(center.y + pan_y_ - origin.y, grid_step);
    for (float gx = origin.x + off_x; gx < origin.x + canvas_w; gx += grid_step) {
        dl->AddLine(ImVec2(gx, origin.y), ImVec2(gx, origin.y + canvas_h), IM_COL32(36, 44, 56, 70), 1.0f);
    }
    for (float gy = origin.y + off_y; gy < origin.y + canvas_h; gy += grid_step) {
        dl->AddLine(ImVec2(origin.x, gy), ImVec2(origin.x + canvas_w, gy), IM_COL32(36, 44, 56, 70), 1.0f);
    }

    if (graph.empty()) {
        const char* empty_msg = "Knowledge Graph is empty. Browse or transclude documents to populate nodes.";
        dl->AddText(ImVec2(origin.x + 20.0f, origin.y + 20.0f), IM_COL32(139, 148, 158, 255), empty_msg);
        dl->PopClipRect();
        return;
    }

    const std::optional<std::size_t> focus = hovered_node.has_value() ? hovered_node : selected_node_;
    std::unordered_set<std::size_t> focus_neighbors;
    if (focus.has_value()) {
        focus_neighbors.insert(*focus);
        for (std::size_t nb : graph.neighbors_of(*focus)) {
            focus_neighbors.insert(nb);
        }
    }

    const auto& nodes = graph.nodes();
    const auto& edges = graph.edges();

    // 1. Draw directed edges
    for (const auto& e : edges) {
        if (e.source_idx >= nodes.size() || e.target_idx >= nodes.size()) continue;
        const bool is_hl = focus.has_value() && (e.source_idx == *focus || e.target_idx == *focus);
        const bool is_dim = focus.has_value() && !is_hl;

        const ImVec2 p0 = world_to_screen(nodes[e.source_idx].x, nodes[e.source_idx].y);
        const ImVec2 p1 = world_to_screen(nodes[e.target_idx].x, nodes[e.target_idx].y);
        const float thick = (e.type == core::LinkType::Transclusion ? 2.2f : 1.3f) +
                            std::min(2.5f, static_cast<float>(e.weight - 1U) * 0.4f);
        const ImU32 col = edge_color(e.type, is_hl, is_dim);
        dl->AddLine(p0, p1, col, is_hl ? (thick + 0.8f) : thick);

        // Directional arrowhead near target node edge
        const float dx = p1.x - p0.x;
        const float dy = p1.y - p0.y;
        const float len = std::sqrt(dx * dx + dy * dy);
        const float target_r = nodes[e.target_idx].radius * zoom_;
        if (len > target_r + 14.0f) {
            const float ux = dx / len;
            const float uy = dy / len;
            const ImVec2 tip(p1.x - ux * (target_r + 2.0f), p1.y - uy * (target_r + 2.0f));
            const float aw = 7.0f;
            const float ah = 4.0f;
            const ImVec2 left(tip.x - ux * aw - uy * ah, tip.y - uy * aw + ux * ah);
            const ImVec2 right(tip.x - ux * aw + uy * ah, tip.y - uy * aw - ux * ah);
            dl->AddTriangleFilled(tip, left, right, col);
        }
    }

    // 2. Draw nodes & labels
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        const auto& n = nodes[i];
        const bool is_focused = focus.has_value() && (*focus == i);
        const bool is_neighbor = focus.has_value() && focus_neighbors.contains(i);
        const bool is_dim = focus.has_value() && !is_neighbor;

        const ImVec2 p = world_to_screen(n.x, n.y);
        const float r = std::max(4.0f, n.radius * zoom_);
        const ImU32 fill = node_fill_color(n.origin, is_dim);

        if (is_focused || n.transclusion_degree > 0) {
            dl->AddCircleFilled(p, r + (is_focused ? 6.0f : 3.5f),
                IM_COL32(88, 166, 255, is_focused ? 75 : 32), 20);
        }
        dl->AddCircleFilled(p, r, fill, 20);

        const ImU32 border = is_focused
            ? IM_COL32(255, 255, 255, 245)
            : (n.pinned ? IM_COL32(240, 180, 41, 220) : IM_COL32(22, 27, 34, 210));
        dl->AddCircle(p, r, border, 20, is_focused ? 2.2f : 1.2f);

        if (zoom_ >= 0.55f || is_neighbor) {
            const ImU32 text_col = is_dim ? IM_COL32(139, 148, 158, 95) : IM_COL32(230, 237, 243, 235);
            dl->AddText(ImVec2(p.x + r + 5.0f, p.y - 7.0f), text_col,
                n.label.data(), n.label.data() + n.label.size());
        }
    }

    dl->PopClipRect();

    if (hovered_node.has_value() && *hovered_node < nodes.size()) {
        const auto& n = nodes[*hovered_node];
        ImGui::BeginTooltip();
        ImGui::TextUnformatted(n.canonical_uri.c_str());
        ImGui::TextDisabled("%s | In: %u | Out: %u | Transclusions: %u%s",
            origin_label(n.origin), n.in_degree, n.out_degree, n.transclusion_degree,
            n.pinned ? " [Pinned]" : "");
        ImGui::TextDisabled("Double-click to open | Drag to pin | Right-click to unpin");
        ImGui::EndTooltip();
    }
}

} // namespace xanadu::ui
