#pragma once

#include <xanadu/core/document.hpp>
#include <xanadu/core/link_store.hpp>
#include <xanadu/engine/navigation_history.hpp>
#include <xanadu/js/js_runtime.hpp>
#include <xanadu/layout/bridge_geometry.hpp>
#include <xanadu/layout/layout_engine.hpp>
#include <xanadu/net/tofu_store.hpp>
#include <xanadu/net/uri.hpp>

#include <cstdint>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <utility>
#include <vector>

namespace xanadu::engine {

struct TabState {
    std::uint64_t tab_id{0};
    std::uint64_t active_nav_seq{0};
    std::stop_source active_stop_source;
    bool is_loading{false};
    bool routed_via_tor{false};
    bool ephemeral_tor_session{false}; // Excluded from SessionStore disk persistence when true
    std::string status_message;

    std::string address_input;
    net::ParsedUri current_uri;
    NavigationHistory history;

    std::unique_ptr<core::XanaduDocument> document;
    std::unique_ptr<js::JsSandboxContext> js_context;
    js::JsExecStats last_js_stats;
    std::vector<std::string> js_logs;

    layout::LayoutOutput layout_cache;
    float cached_width{0.0f};
    std::uint8_t cached_layer_mask{0};
    bool cached_reader_hide_chrome{false};
    std::uint64_t cached_image_epoch{0};

    layout::PaneViewportGeometry viewport_geom;
    std::optional<float> pending_scroll_target_y;
    std::optional<core::LogicalRange> pending_highlight_range;

    std::optional<std::uint32_t> selection_anchor;
    std::optional<core::LogicalRange> selection_range;
    std::string note_append_input;

    // Gemini TOFU mismatch warning & status 10/11 input prompt state
    std::optional<net::TofuCheckResult> pending_tofu_mismatch;
    std::optional<std::pair<int, std::string>> pending_gemini_input;
    std::string gemini_input_buf;

    void ensure_layout_up_to_date(
        const layout::LayoutEngine& engine,
        const layout::TextMeasurer& measurer,
        float viewport_width,
        std::uint8_t layer_mask,
        bool reader_hide_chrome,
        const layout::ImageSizeProvider& image_size_provider = {},
        std::uint64_t image_cache_epoch = 0);

    void attach_document(
        std::unique_ptr<core::XanaduDocument> doc,
        core::LinkStore* link_store,
        const std::vector<std::string>& inline_scripts,
        bool run_page_scripts,
        js::SandboxConfig js_cfg = {});
};

class PaneModel {
public:
    explicit PaneModel(std::uint64_t id) : pane_id_(id) {}

    [[nodiscard]] std::uint64_t pane_id() const noexcept { return pane_id_; }
    [[nodiscard]] std::vector<TabState>& tabs() noexcept { return tabs_; }
    [[nodiscard]] const std::vector<TabState>& tabs() const noexcept { return tabs_; }

    [[nodiscard]] std::size_t active_tab_index() const noexcept { return active_tab_idx_; }
    void set_active_tab_index(std::size_t idx) noexcept;

    [[nodiscard]] TabState* active_tab() noexcept;
    [[nodiscard]] const TabState* active_tab() const noexcept;
    [[nodiscard]] TabState* find_tab_by_id(std::uint64_t tab_id) noexcept;

    TabState& add_tab(std::uint64_t tab_id, bool make_active = true);
    bool close_tab(std::size_t idx);

private:
    std::uint64_t pane_id_{0};
    std::vector<TabState> tabs_;
    std::size_t active_tab_idx_{0};
};

} // namespace xanadu::engine
