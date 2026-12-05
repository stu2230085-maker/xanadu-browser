#include "inspector_panel.hpp"
#include "texture_cache.hpp"

#include <imgui.h>

#include <chrono>

namespace xanadu::ui {

void InspectorPanel::render(
    bool& open,
    engine::Workspace& workspace,
    const NavigateCallback& on_open_uri,
    TextureCache& texture_cache) {

    if (!open) return;

    const auto* active_tab = workspace.active_tab();
    auto* link_store = workspace.link_store();
    auto& settings = workspace.settings();
    const auto& pm = workspace.privacy_manager();

    ImGui::BeginChild("##InspectorPanel", ImVec2(292.0f, 0.0f), ImGuiChildFlags_Borders);
    ImGui::TextUnformatted("Xanadu Inspector");
    ImGui::SameLine();
    if (ImGui::SmallButton("Refresh")) {
        read_cache_valid_ = false;
    }
    ImGui::Separator();

    const auto* active_document = active_tab == nullptr ? nullptr : active_tab->document.get();
    const std::string document_id = active_document == nullptr ? std::string{} : active_document->id().value;
    const std::uint64_t document_revision =
        active_document == nullptr ? 0 : active_document->revision();
    const std::string document_uri =
        active_document == nullptr ? std::string{} : active_document->canonical_uri();
    const auto now = std::chrono::steady_clock::now();
    const bool cache_expired = now - cached_at_ >= std::chrono::seconds(1);
    if (!read_cache_valid_ ||
        cached_link_store_ != link_store ||
        cached_document_id_ != document_id ||
        cached_document_revision_ != document_revision ||
        cached_document_uri_ != document_uri ||
        cache_expired) {
        cached_backlinks_.clear();
        cached_notes_.clear();
        cached_snapshots_.clear();
        if (link_store != nullptr) {
            if (active_document != nullptr) {
                if (auto result = link_store->get_backlinks(active_document->id()); result.is_ok()) {
                    cached_backlinks_ = std::move(result.value());
                }
            }
            if (auto result = link_store->list_xanadu_documents(); result.is_ok()) {
                cached_notes_ = std::move(result.value());
            }
        }
        if (active_document != nullptr) {
            cached_snapshots_ = workspace.list_snapshots_for_uri(document_uri, 16);
        }
        cached_link_store_ = link_store;
        cached_document_id_ = document_id;
        cached_document_revision_ = document_revision;
        cached_document_uri_ = document_uri;
        cached_at_ = now;
        read_cache_valid_ = true;
    }

    if (ImGui::CollapsingHeader("Full-Text Search (FTS5)", ImGuiTreeNodeFlags_DefaultOpen)) {
        static char search_buf[256] = "";
        static std::vector<search::SearchHit> last_hits;
        ImGui::SetNextItemWidth(-54.0f);
        const bool enter = ImGui::InputTextWithHint(
            "##FtsSearch", "Search (JP/EN)...", search_buf, sizeof(search_buf),
            ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::SameLine();
        if (enter || ImGui::Button("Find")) {
            last_hits = workspace.search_documents(search_buf, 16);
        }
        if (!last_hits.empty()) {
            for (std::size_t i = 0; i < last_hits.size(); ++i) {
                const auto& hit = last_hits[i];
                const std::string title = hit.title.empty() ? hit.canonical_uri : hit.title;
                const std::string label = title + "##sh" + std::to_string(i);
                if (ImGui::Selectable(label.c_str())) {
                    workspace.open_search_hit(workspace.active_pane_index(), hit);
                }
                if (!hit.snippet_utf8.empty()) {
                    ImGui::TextDisabled("%s", hit.snippet_utf8.c_str());
                }
            }
        }
    }

    if (pm != nullptr && ImGui::CollapsingHeader("Tor & Privacy", ImGuiTreeNodeFlags_DefaultOpen)) {
        const char* modes[] = {"Direct (.onion Fail-Closed)", "AutoOnion (Default)", "TorOnly (All Traffic)"};
        int mode_idx = static_cast<int>(pm->routing_mode());
        if (ImGui::Combo("Routing", &mode_idx, modes, 3)) {
            pm->set_routing_mode(static_cast<privacy::RoutingMode>(mode_idx));
        }

        const auto cur_proxy = pm->tor_proxy();
        ImGui::TextDisabled("Proxy: %s", cur_proxy ? cur_proxy->canonical_url().c_str() : "(none)");
        if (ImGui::SmallButton("Daemon :9050")) {
            if (auto ep = privacy::Socks5hEndpoint::parse("socks5h://127.0.0.1:9050"); ep.is_ok()) {
                pm->set_tor_proxy(ep.value());
            }
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Browser :9150")) {
            if (auto ep = privacy::Socks5hEndpoint::parse("socks5h://127.0.0.1:9150"); ep.is_ok()) {
                pm->set_tor_proxy(ep.value());
            }
        }

        bool block_trackers = pm->tracker_blocking_enabled();
        if (ImGui::Checkbox("Block Trackers", &block_trackers)) {
            pm->set_tracker_blocking_enabled(block_trackers);
        }
        ImGui::Checkbox("Persist Tor History", &settings.persist_tor_history);

        ImGui::BeginDisabled(workspace.tor_control_busy());
        if (ImGui::Button("New Circuit (NEWNYM)")) {
            if (workspace.request_rotate_tor_circuits_async()) {
                texture_cache.purge_ephemeral();
                if (auto* tab = workspace.active_tab(); tab != nullptr) {
                    tab->status_message = "Tor circuit rotation requested";
                }
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Check Tor")) {
            if (workspace.request_refresh_tor_status_async()) {
                if (auto* tab = workspace.active_tab(); tab != nullptr) {
                    tab->status_message = "Checking Tor ControlPort...";
                }
            }
        }
        ImGui::EndDisabled();

        if (workspace.tor_control_busy()) {
            ImGui::TextDisabled("Tor control operation in progress...");
        } else if (const int cooldown = pm->seconds_until_newnym_ready(); cooldown > 0) {
            ImGui::TextDisabled("NEWNYM available in %d s", cooldown);
        }

        const auto& tor_st = workspace.last_tor_status();
        if (tor_st.connected) {
            ImGui::TextColored(ImVec4(0.45f, 0.90f, 0.55f, 1.0f),
                "ControlPort: %d%% (%s)", tor_st.progress, tor_st.summary.c_str());
        } else if (!tor_st.summary.empty()) {
            ImGui::TextDisabled("ControlPort: %s", tor_st.summary.c_str());
        }

        const auto st = pm->stats();
        ImGui::TextDisabled("Epoch: %llu | Tor: %llu | Blocked: %llu",
            static_cast<unsigned long long>(pm->current_isolation_epoch()),
            static_cast<unsigned long long>(st.requests_tor),
            static_cast<unsigned long long>(st.trackers_blocked));
    }

    if (ImGui::CollapsingHeader("Annotation Layers", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::Checkbox("Original Markup", &settings.show_original_layer);
        ImGui::Checkbox("Reader Layer", &settings.show_reader_layer);
        ImGui::Checkbox("User Notes / Highlights", &settings.show_user_notes_layer);
        ImGui::Checkbox("Reader Mode (Hide Nav/Chrome)", &settings.reader_hide_chrome);
        ImGui::Checkbox("Run Page JS (QuickJS-ng)", &settings.run_page_scripts);
    }

    if (ImGui::CollapsingHeader("Active Span", ImGuiTreeNodeFlags_DefaultOpen)) {
        if (active_tab != nullptr && active_tab->document != nullptr) {
            ImGui::TextWrapped("DocID: %s", active_tab->document->id().value.c_str());
            ImGui::Text("Bytes: %u | Pieces: %zu | Anns: %zu",
                active_tab->document->byte_length(),
                active_tab->document->piece_table().pieces().size(),
                active_tab->document->annotations().live_count());
            if (active_tab->selection_range.has_value()) {
                const auto r = *active_tab->selection_range;
                ImGui::Text("Selection: [%u..%u) (%u B)", r.start_byte, r.end_byte, r.length());
            } else {
                ImGui::TextDisabled("Drag across text to select a span.");
            }
        } else {
            ImGui::TextDisabled("No active document.");
        }
    }

    if (link_store != nullptr && ImGui::CollapsingHeader("Backlinks", ImGuiTreeNodeFlags_DefaultOpen)) {
        if (active_tab != nullptr && active_tab->document != nullptr) {
            if (!cached_backlinks_.empty()) {
                for (const auto& rec : cached_backlinks_) {
                    const char* badge = (rec.type == core::LinkType::Transclusion) ? "[TRANS]" : "[LINK]";
                    std::string label = std::string(badge) + " " + rec.source.doc_id.value +
                                        "##bl" + std::to_string(rec.link_id);
                    if (ImGui::Selectable(label.c_str()) && on_open_uri) {
                        std::string nav_uri = rec.source.doc_id.value;
                        if (const auto hash = nav_uri.find("#fnv:"); hash != std::string::npos) {
                            nav_uri.resize(hash);
                        }
                        on_open_uri(nav_uri);
                    }
                }
            } else {
                ImGui::TextDisabled("No backlinks indexed for this document yet.");
            }
        }
    }

    if (link_store != nullptr && ImGui::CollapsingHeader("Local xanadu:// Notes", ImGuiTreeNodeFlags_DefaultOpen)) {
        if (!cached_notes_.empty()) {
            for (const auto& uri : cached_notes_) {
                if (ImGui::Selectable(uri.c_str()) && on_open_uri) {
                    on_open_uri(uri);
                }
            }
        } else {
            ImGui::TextDisabled("No saved notes yet.");
        }
    }

    if (active_tab != nullptr && active_tab->document &&
        ImGui::CollapsingHeader("Time-Travel Snapshots", ImGuiTreeNodeFlags_DefaultOpen)) {
        if (workspace.active_diff().has_value()) {
            const auto& d = *workspace.active_diff();
            ImGui::TextColored(ImVec4(0.94f, 0.71f, 0.16f, 1.0f),
                "Active Diff: moved=%zu mod=%zu ins=%zu del=%zu",
                d.moved_count, d.modified_count, d.inserted_count, d.deleted_count);
            if (ImGui::SmallButton("Clear Diff Ribbons")) {
                workspace.clear_active_diff();
            }
        }
        if (cached_snapshots_.empty()) {
            ImGui::TextDisabled("No snapshots stored for this URI (Tor/ephemeral excluded).");
        } else {
            for (std::size_t i = 0; i < cached_snapshots_.size(); ++i) {
                const auto& s = cached_snapshots_[i];
                ImGui::PushID(static_cast<int>(s.snapshot_id));
                ImGui::Text("#%lld  (%zu B)", static_cast<long long>(s.snapshot_id), s.byte_length);
                if (i + 1 < cached_snapshots_.size()) {
                    ImGui::SameLine();
                    if (ImGui::SmallButton("Diff vs Prev")) {
                        (void)workspace.open_diff_view(cached_snapshots_[i + 1].snapshot_id, s.snapshot_id);
                    }
                }
                ImGui::PopID();
            }
        }
    }

    if (active_tab != nullptr && !active_tab->js_logs.empty() &&
        ImGui::CollapsingHeader("JS Console / Logs")) {
        for (const auto& line : active_tab->js_logs) {
            ImGui::TextWrapped("%s", line.c_str());
        }
    }

    ImGui::EndChild();
}

} // namespace xanadu::ui
