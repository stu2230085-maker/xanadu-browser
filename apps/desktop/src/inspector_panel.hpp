#pragma once

#include <xanadu/engine/workspace.hpp>

#include <functional>
#include <string>

namespace xanadu::ui {

class InspectorPanel {
public:
    using NavigateCallback = std::function<void(const std::string& uri)>;

    void render(
        bool& open,
        engine::Workspace& workspace,
        const NavigateCallback& on_open_uri) const;
};

} // namespace xanadu::ui
