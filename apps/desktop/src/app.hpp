#pragma once

#include "bridge_renderer.hpp"
#include "command_palette.hpp"
#include "font_manager.hpp"
#include "graph_canvas.hpp"
#include "inspector_panel.hpp"
#include "texture_cache.hpp"

#include <xanadu/engine/workspace.hpp>
#include <xanadu/ext/vim_navigator.hpp>

#include <filesystem>
#include <optional>
#include <string>

namespace xanadu::ui {

struct TransclusionDragPayload {
    std::string source_doc_id;
    std::uint32_t byte_offset{0};
    std::uint32_t byte_length{0};
    std::string preview_text;
};

struct ImageCropSelection {
    std::size_t pane_idx{0};
    std::string origin_doc_id;
    std::string image_uri;
    std::string alt_text;
    core::NormalizedRect crop{0.0f, 0.0f, 1.0f, 1.0f};
    bool dragging{false};
    float start_u{0.0f};
    float start_v{0.0f};
};

// Thin SDL3 + Dear ImGui presentation & input shell delegating all browser state to engine::Workspace.
class XanaduApp {
public:
    explicit XanaduApp(std::filesystem::path db_path = "xanadu_links.sqlite3");
    ~XanaduApp();

    int run();

private:
    void register_commands();
    void sync_omnibar_from_active_tab();
    void handle_vim_input();
    void render_frame();
    void render_omnibar();
    void render_pane(std::size_t pane_idx, float width_px);
    void render_status_bar();

    engine::Workspace workspace_;
    FontManager font_manager_;
    TextureCache texture_cache_;
    GraphCanvas graph_canvas_;
    BridgeRenderer bridge_renderer_;
    InspectorPanel inspector_panel_;
    CommandPalette command_palette_;
    ext::VimNavigator vim_nav_;

    bool inspector_open_{true};
    char omnibar_buf_[1024]{};
    std::optional<TransclusionDragPayload> active_drag_payload_;
    std::optional<ImageCropSelection> active_image_crop_;
};

} // namespace xanadu::ui
