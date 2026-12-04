#pragma once

#include "core/link_store.hpp"
#include "layout/bridge_geometry.hpp"
#include "layout/text_measurer.hpp"
#include "ui/pane_controller.hpp"

#include <imgui.h>

#include <vector>

namespace xanadu::ui {

// Renders translucent transpointing Bezier ribbons between adjacent panes on ImGui::GetForegroundDrawList(),
// clipped strictly to the pane canvas rect so ribbons never overlap the omnibar, inspector, or status bar.
class BridgeRenderer {
public:
    void render_bridges(
        std::vector<PaneState>& panes,
        const core::LinkStore& link_store,
        const layout::TextMeasurer& measurer,
        const ImVec2& canvas_min,
        const ImVec2& canvas_max) const;
};

} // namespace xanadu::ui
