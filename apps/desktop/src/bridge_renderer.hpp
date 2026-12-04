#pragma once

#include <xanadu/core/link_store.hpp>
#include <xanadu/engine/tab_manager.hpp>
#include <xanadu/layout/text_measurer.hpp>
#include <xanadu/versioning/diff_engine.hpp>

#include <imgui.h>

#include <optional>
#include <vector>

namespace xanadu::ui {

class BridgeRenderer {
public:
    void render_bridges(
        std::vector<engine::PaneModel>& panes,
        const core::LinkStore& link_store,
        const layout::TextMeasurer& measurer,
        const ImVec2& canvas_min,
        const ImVec2& canvas_max,
        const std::optional<versioning::DocumentDiffResult>& active_diff = std::nullopt) const;
};

} // namespace xanadu::ui
