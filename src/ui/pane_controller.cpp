#include "ui/pane_controller.hpp"

#include <cmath>

namespace xanadu::ui {

void PaneState::ensure_layout_up_to_date(
    const layout::LayoutEngine& engine,
    const layout::TextMeasurer& measurer,
    float viewport_width,
    std::uint8_t layer_mask,
    bool reader_hide_chrome) {

    if (!document) {
        layout_cache = layout::LayoutOutput{};
        return;
    }

    const bool dirty =
        (layout_cache.doc_revision != document->revision()) ||
        (std::fabs(cached_width - viewport_width) > 1.0f) ||
        (cached_layer_mask != layer_mask) ||
        (cached_reader_hide_chrome != reader_hide_chrome);

    if (!dirty) {
        return;
    }

    layout::LayoutConfig cfg;
    cfg.viewport_width = viewport_width;
    cfg.visible_layer_mask = layer_mask;
    cfg.reader_hide_chrome = reader_hide_chrome;

    layout_cache = engine.layout_document(*document, measurer, cfg);
    cached_width = viewport_width;
    cached_layer_mask = layer_mask;
    cached_reader_hide_chrome = reader_hide_chrome;
}

void PaneState::attach_document(
    std::unique_ptr<core::XanaduDocument> doc,
    core::LinkStore* link_store,
    const std::vector<std::string>& inline_scripts,
    bool run_page_scripts) {

    if (js_context) {
        js_context->unbind_document();
    }
    document = std::move(doc);
    selection_anchor.reset();
    selection_range.reset();
    layout_cache = layout::LayoutOutput{};
    cached_width = 0.0f;

    js_context = std::make_unique<js::JsSandboxContext>();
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
                    // Non-fatal: log JS error (e.g. unimplemented DOM API) and never block rendering or Xanadu features
                    js_logs.push_back("[JS Non-Fatal] " + res.return_value_or_error);
                }
            }
        } else {
            last_js_stats = js_context->current_stats();
        }
    }
}

} // namespace xanadu::ui
