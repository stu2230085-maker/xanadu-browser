#pragma once

#include <xanadu/core/link_store.hpp>
#include <xanadu/engine/tab_manager.hpp>
#include <xanadu/engine/workspace.hpp>

#include <functional>
#include <string>

namespace xanadu::ui {

class InspectorPanel {
public:
    using NavigateCallback = std::function<void(const std::string& uri)>;

    void render(
        bool& open,
        const engine::TabState* active_tab,
        const core::LinkStore& link_store,
        engine::WorkspaceSettings& settings,
        const NavigateCallback& on_open_uri) const;
};

} // namespace xanadu::ui
