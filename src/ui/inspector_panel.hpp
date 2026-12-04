#pragma once

#include "core/link_store.hpp"
#include "ui/pane_controller.hpp"

#include <cstdint>
#include <functional>
#include <string>

namespace xanadu::ui {

struct InspectorSettings {
    bool open{true};
    bool show_original_layer{true};
    bool show_reader_layer{true};
    bool show_user_notes_layer{true};
    bool reader_hide_chrome{false};
    bool run_page_scripts{true};

    [[nodiscard]] std::uint8_t layer_mask() const noexcept {
        std::uint8_t mask = 0;
        if (show_original_layer) mask |= core::layer_bit(core::AnnotationLayer::Original);
        if (show_reader_layer) mask |= core::layer_bit(core::AnnotationLayer::Reader);
        if (show_user_notes_layer) mask |= core::layer_bit(core::AnnotationLayer::UserNotes);
        return mask;
    }
};

class InspectorPanel {
public:
    using NavigateCallback = std::function<void(const std::string& uri)>;

    void render(
        const PaneState* active_pane,
        const core::LinkStore& link_store,
        InspectorSettings& settings,
        const NavigateCallback& on_open_uri) const;
};

} // namespace xanadu::ui
