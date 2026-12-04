#pragma once

#include "core/buffer_store.hpp"
#include "core/link_store.hpp"
#include "layout/layout_engine.hpp"
#include "net/async_fetch_pool.hpp"
#include "ui/bridge_renderer.hpp"
#include "ui/command_palette.hpp"
#include "ui/font_manager.hpp"
#include "ui/inspector_panel.hpp"
#include "ui/pane_controller.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace xanadu::ui {

class XanaduApp {
public:
    explicit XanaduApp(std::filesystem::path db_path = "xanadu_links.sqlite3");
    ~XanaduApp();

    // Runs the SDL3 + Dear ImGui main loop; returns process exit code.
    int run();

private:
    void init_default_workspace();
    void navigate_pane(std::size_t pane_idx, std::string_view raw_uri, bool push_history = true);
    void process_async_completions();
    void render_frame();
    void render_omnibar();
    void render_pane(std::size_t pane_idx, float width_px);
    void render_status_bar();
    void open_or_create_xanadu_note(std::size_t pane_idx, const std::string& canonical_uri);
    void perform_transclusion(std::size_t target_pane_idx, const TransclusionDragPayload& payload);

    std::filesystem::path db_path_;
    std::shared_ptr<core::BufferStore> buffer_store_;
    std::unique_ptr<core::LinkStore> link_store_;
    std::unique_ptr<net::AsyncFetchPool> fetch_pool_;

    layout::LayoutEngine layout_engine_;
    FontManager font_manager_;
    BridgeRenderer bridge_renderer_;
    InspectorPanel inspector_panel_;
    InspectorSettings inspector_settings_;
    CommandPalette command_palette_;

    std::vector<PaneState> panes_;
    std::size_t active_pane_idx_{0};
    std::uint64_t next_pane_id_{1};
    std::uint64_t next_nav_seq_{1};

    char omnibar_buf_[1024]{};
    std::optional<TransclusionDragPayload> active_drag_payload_;
};

} // namespace xanadu::ui
