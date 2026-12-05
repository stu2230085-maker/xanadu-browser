#pragma once

#include <xanadu/engine/workspace.hpp>

#include <functional>
#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

namespace xanadu::ui {

class TextureCache;

class InspectorPanel {
public:
    using NavigateCallback = std::function<void(const std::string& uri)>;

    void render(
        bool& open,
        engine::Workspace& workspace,
        const NavigateCallback& on_open_uri,
        TextureCache& texture_cache);

private:
    bool read_cache_valid_{false};
    const core::LinkStore* cached_link_store_{nullptr};
    std::string cached_document_id_;
    std::uint64_t cached_document_revision_{0};
    std::string cached_document_uri_;
    std::chrono::steady_clock::time_point cached_at_{};
    std::vector<core::LinkRecord> cached_backlinks_;
    std::vector<std::string> cached_notes_;
    std::vector<versioning::SnapshotMeta> cached_snapshots_;
};

} // namespace xanadu::ui
