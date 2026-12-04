#pragma once

#include "core/document.hpp"
#include "core/link_store.hpp"
#include "ingest/ingest_router.hpp"
#include "js/js_runtime.hpp"
#include "layout/bridge_geometry.hpp"
#include "layout/layout_engine.hpp"
#include "net/uri.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <vector>

namespace xanadu::ui {

struct TransclusionDragPayload {
    std::string source_doc_id;
    std::uint32_t byte_offset{0};
    std::uint32_t byte_length{0};
    std::string preview_text;
};

struct PaneState {
    std::uint64_t pane_id{0};
    std::uint64_t active_nav_seq{0};
    std::stop_source active_stop_source;
    bool is_loading{false};
    std::string status_message;

    std::string address_input;
    net::ParsedUri current_uri;
    std::vector<std::string> history;
    int history_index{-1};

    std::unique_ptr<core::XanaduDocument> document;
    std::unique_ptr<js::JsSandboxContext> js_context;
    js::JsExecStats last_js_stats;
    std::vector<std::string> js_logs;

    // Cached layout (invalidated only when doc->revision() or viewport_width or layer_mask changes)
    layout::LayoutOutput layout_cache;
    float cached_width{0.0f};
    std::uint8_t cached_layer_mask{0};
    bool cached_reader_hide_chrome{false};

    // Viewport geometry recorded each frame for BridgeRenderer
    layout::PaneViewportGeometry viewport_geom;
    std::optional<float> pending_scroll_target_y;

    // Text selection state in document logical byte offsets
    std::optional<std::uint32_t> selection_anchor;
    std::optional<core::LogicalRange> selection_range;

    // Inline editor scratch buffer for mutable xanadu:// notes
    std::string note_append_input;

    void ensure_layout_up_to_date(
        const layout::LayoutEngine& engine,
        const layout::TextMeasurer& measurer,
        float viewport_width,
        std::uint8_t layer_mask,
        bool reader_hide_chrome);

    void attach_document(
        std::unique_ptr<core::XanaduDocument> doc,
        core::LinkStore* link_store,
        const std::vector<std::string>& inline_scripts,
        bool run_page_scripts);
};

} // namespace xanadu::ui
