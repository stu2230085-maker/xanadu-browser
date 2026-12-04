#pragma once

#include <xanadu/core/buffer_store.hpp>
#include <xanadu/core/link_store.hpp>
#include <xanadu/engine/command_bus.hpp>
#include <xanadu/engine/session_store.hpp>
#include <xanadu/engine/tab_manager.hpp>
#include <xanadu/layout/layout_engine.hpp>
#include <xanadu/net/async_fetch_pool.hpp>
#include <xanadu/privacy/privacy_manager.hpp>
#include <xanadu/search/search_index.hpp>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace xanadu::engine {

struct WorkspaceSettings {
    bool show_original_layer{true};
    bool show_reader_layer{true};
    bool show_user_notes_layer{true};
    bool reader_hide_chrome{false};
    bool run_page_scripts{true};
    bool persist_tor_history{false};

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

    // Local xanadu:// note & zero-copy transclusion workflow
    void open_or_create_xanadu_note(std::size_t pane_idx, std::size_t tab_idx, const std::string& canonical_uri);
    bool transclude_into_tab(std::size_t target_pane_idx, std::size_t target_tab_idx, const core::SpanRef& foreign_span);

    // Cross-protocol FTS5 search (xanadu://search)
    [[nodiscard]] search::SearchIndex* search_index() noexcept { return search_index_.get(); }
    [[nodiscard]] const search::SearchIndex* search_index() const noexcept { return search_index_.get(); }
    [[nodiscard]] std::vector<search::SearchHit> search_documents(
        std::string_view query, std::size_t limit = 32) const;
    void open_search_view(std::size_t pane_idx, std::size_t tab_idx, std::string_view query);
    void open_search_hit(std::size_t pane_idx, const search::SearchHit& hit);

    // Gemini TOFU & Input controls
    [[nodiscard]] const std::shared_ptr<net::TofuCertStore>& tofu_store() const noexcept {
        return tofu_store_;
    }
    void approve_tofu_and_reload(std::size_t pane_idx, std::size_t tab_idx);
    void submit_gemini_input(std::size_t pane_idx, std::size_t tab_idx, std::string_view input);

    // Tor / Privacy controls
    [[nodiscard]] const std::shared_ptr<privacy::PrivacyManager>& privacy_manager() const noexcept {
        return privacy_manager_;
    }
    std::string rotate_tor_circuits();
    privacy::TorBootstrapStatus refresh_tor_status();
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
    void index_document_if_allowed(const TabState& tab);

    std::filesystem::path db_path_;
    std::shared_ptr<core::BufferStore> buffer_store_;
    std::shared_ptr<privacy::PrivacyManager> privacy_manager_;
    std::shared_ptr<net::TofuCertStore> tofu_store_;
    std::unique_ptr<core::LinkStore> link_store_;
    std::unique_ptr<SessionStore> session_store_;
    std::unique_ptr<search::SearchIndex> search_index_;
    std::unique_ptr<net::AsyncFetchPool> fetch_pool_;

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
