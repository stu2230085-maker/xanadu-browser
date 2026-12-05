#pragma once

#include <xanadu/graph/knowledge_graph.hpp>

#include <cstddef>
#include <functional>
#include <optional>
#include <string>

namespace xanadu::ui {

// Interactive 2D star-map canvas for xanadu://graph (pan, zoom, drag-to-pin, live physics, double-click open).
class GraphCanvas {
public:
    using OpenUriCallback = std::function<void(const std::string& uri)>;
    using RefreshCallback = std::function<void()>;

    void request_fit() noexcept { needs_fit_ = true; }

    void render(
        graph::KnowledgeGraph& graph,
        const OpenUriCallback& on_open_uri,
        const RefreshCallback& on_refresh);

private:
    void fit_to_view(const graph::KnowledgeGraph& graph, float view_w, float view_h) noexcept;

    float pan_x_{0.0f};
    float pan_y_{0.0f};
    float zoom_{1.0f};
    bool live_physics_{true};
    bool needs_fit_{true};
    bool panning_{false};
    std::optional<std::size_t> dragging_node_;
    std::optional<std::size_t> selected_node_;
};

} // namespace xanadu::ui
