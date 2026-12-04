#include <xanadu/engine/tab_manager.hpp>

#include <algorithm>
#include <cmath>

namespace xanadu::engine {

void TabState::ensure_layout_up_to_date(
    const layout::LayoutEngine& engine,
    const layout::TextMeasurer& measurer,
    float viewport_width,
    std::uint8_t layer_mask,
    bool reader_hide_chrome,
    const layout::ImageSizeProvider& image_size_provider,
    std::uint64_t image_cache_epoch) {

    if (!document) {
        layout_cache = layout::LayoutOutput{};
        return;
    }

    const bool dirty =
        (layout_cache.doc_revision != document->revision()) ||
        (std::fabs(cached_width - viewport_width) > 1.0f) ||
        (cached_layer_mask != layer_mask) ||
        (cached_reader_hide_chrome != reader_hide_chrome) ||
        (cached_image_epoch != image_cache_epoch);

    if (!dirty) {
        return;
    }

    layout::LayoutConfig cfg;
    cfg.viewport_width = viewport_width;
    cfg.visible_layer_mask = layer_mask;
    cfg.reader_hide_chrome = reader_hide_chrome;
    cfg.image_size_provider = image_size_provider;

    layout_cache = engine.layout_document(*document, measurer, cfg);
    cached_width = viewport_width;
    cached_layer_mask = layer_mask;
    cached_reader_hide_chrome = reader_hide_chrome;
    cached_image_epoch = image_cache_epoch;
}

void TabState::attach_document(
    std::unique_ptr<core::XanaduDocument> doc,
    core::LinkStore* link_store,
    const std::vector<std::string>& inline_scripts,
    bool run_page_scripts,
    js::SandboxConfig js_cfg) {

    if (js_context) {
        js_context->unbind_document();
    }
    document = std::move(doc);
    selection_anchor.reset();
    selection_range.reset();
    layout_cache = layout::LayoutOutput{};
    cached_width = 0.0f;

    js_context = std::make_unique<js::JsSandboxContext>(js_cfg);
    js_logs.clear();
    if (document) {
        js_context->bind_document(document.get(), link_store);
        if (run_page_scripts) {
            for (const auto& script : inline_scripts) {
                const auto res = js_context->eval_script(script, document->canonical_uri());
                last_js_stats = res.stats;
                for (const auto& line : res.console_logs) {
                    js_logs.push_back(line);
                }
                if (!res.ok) {
                    js_logs.push_back("[JS Non-Fatal] " + res.return_value_or_error);
                }
            }
        } else {
            last_js_stats = js_context->current_stats();
        }
    }
}

void PaneModel::set_active_tab_index(std::size_t idx) noexcept {
    if (tabs_.empty()) {
        active_tab_idx_ = 0;
        return;
    }
    active_tab_idx_ = std::min(idx, tabs_.size() - 1);
}

TabState* PaneModel::active_tab() noexcept {
    if (tabs_.empty()) return nullptr;
    if (active_tab_idx_ >= tabs_.size()) active_tab_idx_ = tabs_.size() - 1;
    return &tabs_[active_tab_idx_];
}

const TabState* PaneModel::active_tab() const noexcept {
    if (tabs_.empty()) return nullptr;
    const std::size_t idx = std::min(active_tab_idx_, tabs_.size() - 1);
    return &tabs_[idx];
}

TabState* PaneModel::find_tab_by_id(std::uint64_t tab_id) noexcept {
    for (auto& t : tabs_) {
        if (t.tab_id == tab_id) return &t;
    }
    return nullptr;
}

TabState& PaneModel::add_tab(std::uint64_t tab_id, bool make_active) {
    TabState tab;
    tab.tab_id = tab_id;
    tabs_.push_back(std::move(tab));
    if (make_active) {
        active_tab_idx_ = tabs_.size() - 1;
    }
    return tabs_.back();
}

bool PaneModel::close_tab(std::size_t idx) {
    if (tabs_.size() <= 1 || idx >= tabs_.size()) {
        return false; // Keep at least 1 tab per pane
    }
    tabs_[idx].active_stop_source.request_stop();
    tabs_.erase(tabs_.begin() + static_cast<std::ptrdiff_t>(idx));
    if (active_tab_idx_ >= tabs_.size()) {
        active_tab_idx_ = tabs_.size() - 1;
    }
    return true;
}

} // namespace xanadu::engine
