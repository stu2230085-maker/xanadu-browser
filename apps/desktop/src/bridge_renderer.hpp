#pragma once

#include <xanadu/core/link_store.hpp>
#include <xanadu/engine/tab_manager.hpp>
#include <xanadu/layout/text_measurer.hpp>

#include <imgui.h>

#include <vector>

namespace xanadu::ui {

class BridgeRenderer {
public:
    void render_bridges(
        std::vector<engine::PaneModel>& panes,
        const core::LinkStore& link_store,
        const layout::TextMeasurer& measurer,
        const ImVec2& canvas_min,
        const ImVec2& canvas_max) const;
};

} // namespace xanadu::ui
