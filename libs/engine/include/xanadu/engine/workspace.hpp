#pragma once

#include <xanadu/core/buffer_store.hpp>
#include <xanadu/core/link_store.hpp>
#include <xanadu/engine/command_bus.hpp>
#include <xanadu/engine/session_store.hpp>
#include <xanadu/engine/tab_manager.hpp>
#include <xanadu/ext/extension_host.hpp>
#include <xanadu/graph/knowledge_graph.hpp>
#include <xanadu/layout/layout_engine.hpp>
#include <xanadu/media/image_cache.hpp>
#include <xanadu/net/async_fetch_pool.hpp>
#include <xanadu/privacy/privacy_manager.hpp>
#include <xanadu/search/search_index.hpp>
#include <xanadu/versioning/diff_engine.hpp>
#include <xanadu/versioning/snapshot_store.hpp>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_set>
#include <vector>

namespace xanadu::engine {

struct WorkspaceSettings {
    bool show_original_layer{true};
    bool show_reader_layer{true};
    bool show_user_notes_layer{true};
    bool reader_hide_chrome{false};
    bool run_page_scripts{true};
    bool persist_tor_history{false};
    bool vim_mode_enabled{true};

    [[nodiscard]] std::uint8_t layer_mask() const noexcept {
        std::uint8_t mask = 0;
        if (show_original_layer) mask |= core::layer_bit(core::AnnotationLayer::Original);
        if (show_reader_layer) mask |= core::layer_bit(core::AnnotationLayer::Reader);
        if (show_user_notes_layer) mask |= core::layer_bit(core::AnnotationLayer::UserNotes);
        return mask;
    }
};

// Headless browser orchestrator managing panes, multi-tabs, async fetches, transclusions, and session persistence.
class Workspace {
public:
    explicit Workspace(std::filesystem::path db_path = "xanadu_links.sqlite3", std::size_t fetch_workers = 2);
    ~Workspace();

    Workspace(const Workspace&) = delete;
    Workspace& operator=(const Workspace&) = delete;

    void init_default_workspace();
    bool restore_session_or_default();
    void save_session();

    // Pane & Tab management
    [[nodiscard]] std::vector<PaneModel>& panes() noexcept { return panes_; }
    [[nodiscard]] const std::vector<PaneModel>& panes() const noexcept { return panes_; }
    [[nodiscard]] std::size_t active_pane_index() const noexcept { return active_pane_idx_; }
    void set_active_pane_index(std::size_t idx) noexcept;

    [[nodiscard]] TabState* active_tab() noexcept;
    [[nodiscard]] const TabState* active_tab() const noexcept;

    std::size_t add_pane(std::string_view initial_note_uri = {});
    TabState* new_tab_in_pane(std::size_t pane_idx, std::string_view initial_uri = {});
    bool close_tab_in_pane(std::size_t pane_idx, std::size_t tab_idx);

    // Navigation & Async completion pump (call once per frame or test loop)
    void navigate_tab(std::size_t pane_idx, std::size_t tab_idx, std::string_view raw_uri, bool push_history = true);
    void navigate_active_tab(std::string_view raw_uri, bool push_history = true);
    void go_back(std::size_t pane_idx);
    void go_forward(std::size_t pane_idx);
    std::size_t tick();

    // Local xanadu:// note & zero-copy transclusion workflow (text & rectangular image regions)
    void open_or_create_xanadu_note(std::size_t pane_idx, std::size_t tab_idx, const std::string& canonical_uri);
    bool transclude_into_tab(std::size_t target_pane_idx, std::size_t target_tab_idx, const core::SpanRef& foreign_span);
    bool transclude_image_into_tab(
        std::size_t target_pane_idx,
        std::size_t target_tab_idx,
        const core::ImageSpanRef& source_image,
        std::string_view alt_text = {});

    // RAM-only Tor-aware decoded image cache & async loader
    [[nodiscard]] const std::shared_ptr<media::ImageCache>& image_cache() const noexcept { return image_cache_; }
    [[nodiscard]] std::uint64_t image_cache_epoch() const noexcept {
        return image_cache_epoch_.load(std::memory_order_relaxed);
    }
    [[nodiscard]] layout::ImageSizeProvider make_image_size_provider() const;
    void request_image_load(const TabState& tab, std::string_view image_uri);

    // Cross-protocol FTS5 search (xanadu://search)
    [[nodiscard]] search::SearchIndex* search_index() noexcept { return search_index_.get(); }
    [[nodiscard]] const search::SearchIndex* search_index() const noexcept { return search_index_.get(); }
    [[nodiscard]] std::vector<search::SearchHit> search_documents(
        std::string_view query, std::size_t limit = 32) const;
    void open_search_view(std::size_t pane_idx, std::size_t tab_idx, std::string_view query);
    void open_search_hit(std::size_t pane_idx, const search::SearchHit& hit);

    // Knowledge Graph View (xanadu://graph)
    [[nodiscard]] const graph::KnowledgeGraph& knowledge_graph() const noexcept { return knowledge_graph_; }
    [[nodiscard]] graph::KnowledgeGraph& knowledge_graph_mut() noexcept { return knowledge_graph_; }
    const graph::KnowledgeGraph& rebuild_knowledge_graph(std::size_t max_nodes = 512);
    void open_graph_view(std::size_t pane_idx, std::size_t tab_idx);

    // Sandboxed QuickJS-ng user extensions (onBeforeFetch, onIngest, registerCommand)
    [[nodiscard]] ext::ExtensionHost& extension_host() noexcept { return extension_host_; }
    [[nodiscard]] const ext::ExtensionHost& extension_host() const noexcept { return extension_host_; }
    ext::ExtensionLoadResult load_extension_script(std::string_view name, std::string_view js_code);
    std::size_t load_extensions_from_directory(const std::filesystem::path& extensions_dir);
    void sync_extension_commands_to_bus();

    // Gemini TOFU & Input controls
    [[nodiscard]] const std::shared_ptr<net::TofuCertStore>& tofu_store() const noexcept {
        return tofu_store_;
    }
    void approve_tofu_and_reload(std::size_t pane_idx, std::size_t tab_idx);
    void submit_gemini_input(std::size_t pane_idx, std::size_t tab_idx, std::string_view input);

    // Time-Travel Snapshots & Side-by-Side DiffView
    [[nodiscard]] versioning::SnapshotStore* snapshot_store() noexcept { return snapshot_store_.get(); }
    [[nodiscard]] const versioning::SnapshotStore* snapshot_store() const noexcept { return snapshot_store_.get(); }
    [[nodiscard]] std::vector<versioning::SnapshotMeta> list_snapshots_for_uri(
        std::string_view canonical_uri, std::size_t limit = 32) const;
    bool open_diff_view(std::int64_t old_snapshot_id, std::int64_t new_snapshot_id);
    bool open_latest_diff_for_active_tab();
    [[nodiscard]] const std::optional<versioning::DocumentDiffResult>& active_diff() const noexcept {
        return active_diff_;
    }
    void clear_active_diff() noexcept { active_diff_.reset(); }

    // Tor / Privacy controls
    [[nodiscard]] const std::shared_ptr<privacy::PrivacyManager>& privacy_manager() const noexcept {
        return privacy_manager_;
    }
    std::string rotate_tor_circuits();
    privacy::TorBootstrapStatus refresh_tor_status();
    bool request_rotate_tor_circuits_async();
    bool request_refresh_tor_status_async();
    [[nodiscard]] bool tor_control_busy() const noexcept {
        return tor_control_busy_.load(std::memory_order_acquire);
    }
    [[nodiscard]] const privacy::TorBootstrapStatus& last_tor_status() const noexcept {
        return last_tor_status_;
    }

    [[nodiscard]] core::LinkStore* link_store() noexcept { return link_store_.get(); }
    [[nodiscard]] const core::LinkStore* link_store() const noexcept { return link_store_.get(); }
    [[nodiscard]] const std::shared_ptr<core::BufferStore>& buffer_store() const noexcept { return buffer_store_; }
    [[nodiscard]] const layout::LayoutEngine& layout_engine() const noexcept { return layout_engine_; }
    [[nodiscard]] WorkspaceSettings& settings() noexcept { return settings_; }
    [[nodiscard]] const WorkspaceSettings& settings() const noexcept { return settings_; }
    [[nodiscard]] CommandBus& command_bus() noexcept { return command_bus_; }

private:
    struct ImageFetchJob {
        net::ParsedUri uri;
        privacy::IsolationContext isolation;
        bool persist_tor{false};
    };

    enum class TorControlOperation {
        RotateCircuits,
        RefreshStatus
    };

    struct TorControlCompletion {
        TorControlOperation operation{TorControlOperation::RefreshStatus};
        std::string rotation_message;
        privacy::TorBootstrapStatus status;
    };

    void index_document_if_allowed(const TabState& tab);
    void capture_snapshot_if_allowed(const TabState& tab);
    void image_worker_loop();
    void tor_control_worker_loop();

    std::filesystem::path db_path_;
    std::shared_ptr<core::BufferStore> buffer_store_;
    std::shared_ptr<privacy::PrivacyManager> privacy_manager_;
    std::shared_ptr<net::TofuCertStore> tofu_store_;
    std::shared_ptr<media::ImageCache> image_cache_;
    std::unique_ptr<core::LinkStore> link_store_;
    std::unique_ptr<SessionStore> session_store_;
    std::unique_ptr<search::SearchIndex> search_index_;
    std::unique_ptr<versioning::SnapshotStore> snapshot_store_;
    std::unique_ptr<net::AsyncFetchPool> fetch_pool_;
    std::optional<versioning::DocumentDiffResult> active_diff_;
    graph::KnowledgeGraph knowledge_graph_;
    ext::ExtensionHost extension_host_;

    std::atomic<std::uint64_t> image_cache_epoch_{0};
    std::mutex image_queue_mutex_;
    std::condition_variable image_queue_cv_;
    std::deque<ImageFetchJob> image_queue_;
    std::unordered_set<std::string> image_attempted_uris_;
    bool image_worker_stop_{false};
    std::thread image_worker_;

    std::atomic<bool> tor_control_busy_{false};
    std::mutex tor_control_mutex_;
    std::condition_variable tor_control_cv_;
    std::deque<TorControlOperation> tor_control_jobs_;
    std::deque<TorControlCompletion> tor_control_completions_;
    bool tor_control_worker_stop_{false};
    std::thread tor_control_worker_;

    layout::LayoutEngine layout_engine_;
    WorkspaceSettings settings_;
    CommandBus command_bus_;
    privacy::TorBootstrapStatus last_tor_status_;

    std::vector<PaneModel> panes_;
    std::size_t active_pane_idx_{0};
    std::uint64_t next_pane_id_{1};
    std::uint64_t next_tab_id_{1};
    std::uint64_t next_nav_seq_{1};
};

} // namespace xanadu::engine
