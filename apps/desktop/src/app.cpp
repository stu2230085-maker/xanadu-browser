#include "app.hpp"
#include "theme.hpp"

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_sdlrenderer3.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace xanadu::ui {

namespace {

constexpr const char* kTransclusionDndType = "XANADU_SPAN_REF";
constexpr const char* kImageTransclusionDndType = "XANADU_IMG_SPAN";

void copy_to_buf(char* dst, std::size_t dst_size, std::string_view src) noexcept {
    const std::size_t n = std::min(src.size(), dst_size - 1);
    std::memcpy(dst, src.data(), n);
    dst[n] = '\0';
}

} // namespace

XanaduApp::XanaduApp(std::filesystem::path db_path)
    : workspace_(std::move(db_path), 3) {}

XanaduApp::~XanaduApp() {
    workspace_.save_session();
}

void XanaduApp::register_commands() {
    auto& bus = workspace_.command_bus();
    bus.clear();
    bus.register_command({"tab.new", "New Tab in Active Pane", "Ctrl+T", [this]() {
        (void)workspace_.new_tab_in_pane(workspace_.active_pane_index());
        sync_omnibar_from_active_tab();
    }});
    bus.register_command({"note.new", "New Synthesis Note (xanadu://notes/...)", "", [this]() {
        const std::size_t p = workspace_.active_pane_index();
        (void)workspace_.new_tab_in_pane(p, "xanadu://notes/note-" + std::to_string(workspace_.panes()[p].tabs().size() + 1));
        sync_omnibar_from_active_tab();
    }});
    bus.register_command({"pane.split", "Split Pane (Add Pane)", "", [this]() {
        (void)workspace_.add_pane();
    }});
    bus.register_command({"ui.inspector", "Toggle Right Inspector", "", [this]() {
        inspector_open_ = !inspector_open_;
    }});
    bus.register_command({"view.reader", "Toggle Reader Mode (Hide Chrome)", "", [this]() {
        workspace_.settings().reader_hide_chrome = !workspace_.settings().reader_hide_chrome;
    }});
    bus.register_command({"nav.gopher", "Open Floodgap Gopherhole (gopher://gopher.floodgap.com/)", "", [this]() {
        workspace_.navigate_active_tab("gopher://gopher.floodgap.com/", true);
        sync_omnibar_from_active_tab();
    }});
    bus.register_command({"tor.newnym", "New Tor Circuit (SIGNAL NEWNYM)", "", [this]() {
        if (workspace_.request_rotate_tor_circuits_async()) {
            texture_cache_.purge_ephemeral();
            if (auto* tab = workspace_.active_tab(); tab != nullptr) {
                tab->status_message = "Tor circuit rotation requested";
            }
        }
    }});
    bus.register_command({"tor.toggle_only", "Toggle Tor-Only Routing Mode", "", [this]() {
        if (const auto& pm = workspace_.privacy_manager(); pm != nullptr) {
            const auto next = (pm->routing_mode() == privacy::RoutingMode::TorOnly)
                ? privacy::RoutingMode::AutoOnion
                : privacy::RoutingMode::TorOnly;
            pm->set_routing_mode(next);
        }
    }});
    bus.register_command({"search.open", "Full-Text Search (xanadu://search)", "Ctrl+Shift+F", [this]() {
        workspace_.navigate_active_tab("xanadu://search", true);
        sync_omnibar_from_active_tab();
    }});
    bus.register_command({"graph.open", "Knowledge Graph View (xanadu://graph)", "Ctrl+Shift+G", [this]() {
        workspace_.navigate_active_tab("xanadu://graph", true);
        graph_canvas_.request_fit();
        sync_omnibar_from_active_tab();
    }});
    bus.register_command({"versioning.diff", "Time-Travel: Diff Latest 2 Snapshots", "", [this]() {
        if (!workspace_.open_latest_diff_for_active_tab()) {
            if (auto* tab = workspace_.active_tab(); tab != nullptr) {
                tab->status_message = "Need at least 2 saved snapshots to diff";
            }
        }
    }});
    bus.register_command({"ext.vim_toggle", "Toggle Vim Keyboard Navigation (j/k/f)", "", [this]() {
        workspace_.settings().vim_mode_enabled = !workspace_.settings().vim_mode_enabled;
        vim_nav_.set_enabled(workspace_.settings().vim_mode_enabled);
    }});
    bus.register_command({"ext.reload_dir", "Reload User Extensions from ./extensions/", "", [this]() {
        workspace_.extension_host().unload_all();
        const std::size_t n = workspace_.load_extensions_from_directory("extensions");
        if (auto* tab = workspace_.active_tab(); tab != nullptr) {
            tab->status_message = "Loaded " + std::to_string(n) + " extension(s) from ./extensions/";
        }
    }});

    workspace_.sync_extension_commands_to_bus();
}

void XanaduApp::sync_omnibar_from_active_tab() {
    if (const auto* tab = workspace_.active_tab(); tab != nullptr) {
        copy_to_buf(omnibar_buf_, sizeof(omnibar_buf_), tab->address_input);
    }
}

void XanaduApp::handle_vim_input() {
    vim_nav_.set_enabled(workspace_.settings().vim_mode_enabled);
    if (!vim_nav_.enabled() || command_palette_.is_open()) {
        return;
    }

    const ImGuiIO& io = ImGui::GetIO();
    if (io.WantTextInput || io.KeyCtrl || io.KeyAlt || io.KeySuper) {
        return;
    }

    auto apply_action = [this](const ext::VimAction& act) {
        auto* tab = workspace_.active_tab();
        const std::size_t p_idx = workspace_.active_pane_index();
        const std::size_t pane_count = workspace_.panes().size();
        switch (act.kind) {
            case ext::VimActionKind::None:
            case ext::VimActionKind::EnterHintMode:
            case ext::VimActionKind::ExitHintMode:
                break;
            case ext::VimActionKind::ScrollBy:
                if (tab != nullptr) {
                    const float max_scroll = std::max(
                        0.0f, tab->layout_cache.total_height - tab->viewport_geom.screen_rect.h);
                    tab->pending_scroll_target_y =
                        std::clamp(tab->viewport_geom.scroll_y + act.delta_y, 0.0f, max_scroll);
                }
                break;
            case ext::VimActionKind::ScrollTop:
                if (tab != nullptr) tab->pending_scroll_target_y = 0.0f;
                break;
            case ext::VimActionKind::ScrollBottom:
                if (tab != nullptr) {
                    tab->pending_scroll_target_y = std::max(
                        0.0f, tab->layout_cache.total_height - tab->viewport_geom.screen_rect.h);
                }
                break;
            case ext::VimActionKind::FocusNextPane:
                if (pane_count > 1) {
                    workspace_.set_active_pane_index((p_idx + 1) % pane_count);
                    sync_omnibar_from_active_tab();
                }
                break;
            case ext::VimActionKind::FocusPrevPane:
                if (pane_count > 1) {
                    workspace_.set_active_pane_index((p_idx + pane_count - 1) % pane_count);
                    sync_omnibar_from_active_tab();
                }
                break;
            case ext::VimActionKind::NextTab:
                if (p_idx < pane_count) {
                    auto& pane = workspace_.panes()[p_idx];
                    if (pane.tabs().size() > 1) {
                        pane.set_active_tab_index((pane.active_tab_index() + 1) % pane.tabs().size());
                        sync_omnibar_from_active_tab();
                    }
                }
                break;
            case ext::VimActionKind::PrevTab:
                if (p_idx < pane_count) {
                    auto& pane = workspace_.panes()[p_idx];
                    if (pane.tabs().size() > 1) {
                        const std::size_t n = pane.tabs().size();
                        pane.set_active_tab_index((pane.active_tab_index() + n - 1) % n);
                        sync_omnibar_from_active_tab();
                    }
                }
                break;
            case ext::VimActionKind::NewTab:
                (void)workspace_.new_tab_in_pane(p_idx);
                sync_omnibar_from_active_tab();
                break;
            case ext::VimActionKind::CloseTab:
                if (p_idx < pane_count) {
                    (void)workspace_.close_tab_in_pane(p_idx, workspace_.panes()[p_idx].active_tab_index());
                    sync_omnibar_from_active_tab();
                }
                break;
            case ext::VimActionKind::GoBack:
                workspace_.go_back(p_idx);
                sync_omnibar_from_active_tab();
                break;
            case ext::VimActionKind::GoForward:
                workspace_.go_forward(p_idx);
                sync_omnibar_from_active_tab();
                break;
            case ext::VimActionKind::OpenCommandPalette:
                command_palette_.open();
                break;
            case ext::VimActionKind::OpenSearch:
                inspector_open_ = true;
                workspace_.navigate_active_tab("xanadu://search", true);
                sync_omnibar_from_active_tab();
                break;
            case ext::VimActionKind::OpenGraph:
                workspace_.navigate_active_tab("xanadu://graph", true);
                graph_canvas_.request_fit();
                sync_omnibar_from_active_tab();
                break;
            case ext::VimActionKind::NavigateHref:
                if (!act.target_href.empty()) {
                    workspace_.navigate_active_tab(act.target_href, true);
                    sync_omnibar_from_active_tab();
                }
                break;
        }
    };

    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        apply_action(vim_nav_.handle_escape());
        return;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Backspace)) {
        apply_action(vim_nav_.handle_backspace());
        return;
    }

    const auto* active = workspace_.active_tab();
    const layout::LayoutOutput* lay_ptr = active ? &active->layout_cache : nullptr;
    const layout::PaneViewportGeometry* vp_ptr = active ? &active->viewport_geom : nullptr;

    for (int i = 0; i < io.InputQueueCharacters.Size; ++i) {
        const ImWchar wch = io.InputQueueCharacters[i];
        if (wch >= 32 && wch <= 126) {
            apply_action(vim_nav_.handle_char(static_cast<char>(wch), lay_ptr, vp_ptr));
        }
    }
}

void XanaduApp::render_omnibar() {
    const auto* active = workspace_.active_tab();
    const auto badge = active ? badge_for_uri(active->current_uri) : ProtocolBadgeStyle{"XANADU", ImVec4(0.12f, 0.38f, 0.62f, 1.0f), ImVec4(1, 1, 1, 1)};

    ImGui::PushStyleColor(ImGuiCol_Button, badge.bg);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, badge.bg);
    ImGui::PushStyleColor(ImGuiCol_Text, badge.fg);
    ImGui::Button(badge.label);
    ImGui::PopStyleColor(3);

    ImGui::SameLine();
    if (ImGui::Button("<")) {
        workspace_.go_back(workspace_.active_pane_index());
        sync_omnibar_from_active_tab();
    }
    ImGui::SameLine();
    if (ImGui::Button(">")) {
        workspace_.go_forward(workspace_.active_pane_index());
        sync_omnibar_from_active_tab();
    }

    ImGui::SameLine();
    const float right_buttons_w = 468.0f;
    ImGui::SetNextItemWidth(std::max(120.0f, ImGui::GetContentRegionAvail().x - right_buttons_w));
    if (ImGui::InputTextWithHint("##Omnibar", "https://, gopher://, gemini://, .onion, xanadu://graph...",
            omnibar_buf_, sizeof(omnibar_buf_), ImGuiInputTextFlags_EnterReturnsTrue)) {
        workspace_.navigate_active_tab(omnibar_buf_, true);
    }

    ImGui::SameLine();
    if (ImGui::Button("Go")) {
        workspace_.navigate_active_tab(omnibar_buf_, true);
    }
    ImGui::SameLine();
    if (ImGui::Button("Graph")) {
        workspace_.navigate_active_tab("xanadu://graph", true);
        graph_canvas_.request_fit();
        sync_omnibar_from_active_tab();
    }
    ImGui::SameLine();
    const bool tor_active = (workspace_.privacy_manager() &&
        workspace_.privacy_manager()->routing_mode() == privacy::RoutingMode::TorOnly) ||
        (active && active->routed_via_tor);
    if (tor_active) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.45f, 0.22f, 0.65f, 1.0f));
    }
    ImGui::BeginDisabled(workspace_.tor_control_busy());
    if (ImGui::Button("NEWNYM")) {
        if (workspace_.request_rotate_tor_circuits_async()) {
            texture_cache_.purge_ephemeral();
            if (auto* tab = workspace_.active_tab(); tab != nullptr) {
                tab->status_message = "Tor circuit rotation requested";
            }
        }
    }
    ImGui::EndDisabled();
    if (tor_active) {
        ImGui::PopStyleColor();
    }
    ImGui::SameLine();
    if (workspace_.tor_control_busy()) {
        ImGui::TextDisabled("Tor busy");
    } else if (const auto& pm = workspace_.privacy_manager(); pm != nullptr) {
        const int cooldown = pm->seconds_until_newnym_ready();
        if (cooldown > 0) {
            ImGui::TextDisabled("NEWNYM %ds", cooldown);
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("+Tab")) {
        (void)workspace_.new_tab_in_pane(workspace_.active_pane_index());
        sync_omnibar_from_active_tab();
    }
    ImGui::SameLine();
    if (ImGui::Button("+Pane") && workspace_.panes().size() < 3) {
        (void)workspace_.add_pane();
    }
    ImGui::SameLine();
    if (ImGui::Button(inspector_open_ ? "Hide Insp" : "Inspector")) {
        inspector_open_ = !inspector_open_;
    }
}

void XanaduApp::render_pane(std::size_t pane_idx, float width_px) {
    auto& pane = workspace_.panes()[pane_idx];
    const bool is_active_pane = (pane_idx == workspace_.active_pane_index());

    ImGui::PushID(static_cast<int>(pane.pane_id()));
    if (is_active_pane) {
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.34f, 0.65f, 1.00f, 0.85f));
    }

    ImGui::BeginChild("##PaneContainer", ImVec2(width_px, 0.0f), ImGuiChildFlags_Borders);
    if (is_active_pane) {
        ImGui::PopStyleColor();
    }

    if (ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        workspace_.set_active_pane_index(pane_idx);
        sync_omnibar_from_active_tab();
    }

    // Multi-tab strip per pane
    if (ImGui::BeginTabBar("##PaneTabs", ImGuiTabBarFlags_AutoSelectNewTabs | ImGuiTabBarFlags_FittingPolicyScroll)) {
        std::optional<std::size_t> tab_to_close;
        for (std::size_t t = 0; t < pane.tabs().size(); ++t) {
            auto& tab = pane.tabs()[t];
            std::string label = tab.document ? tab.document->title() : "New Tab";
            if (label.size() > 24) label = label.substr(0, 21) + "...";
            label += "##t" + std::to_string(tab.tab_id);

            bool tab_open = true;
            const bool* open_ptr = pane.tabs().size() > 1 ? &tab_open : nullptr;
            if (ImGui::BeginTabItem(label.c_str(), open_ptr ? &tab_open : nullptr)) {
                if (pane.active_tab_index() != t) {
                    pane.set_active_tab_index(t);
                    if (is_active_pane) sync_omnibar_from_active_tab();
                }
                ImGui::EndTabItem();
            }
            if (open_ptr != nullptr && !tab_open) {
                tab_to_close = t;
            }
        }
        if (ImGui::TabItemButton("+", ImGuiTabItemFlags_Trailing | ImGuiTabItemFlags_NoTooltip)) {
            (void)workspace_.new_tab_in_pane(pane_idx);
            if (is_active_pane) sync_omnibar_from_active_tab();
        }
        ImGui::EndTabBar();

        if (tab_to_close.has_value()) {
            (void)workspace_.close_tab_in_pane(pane_idx, *tab_to_close);
            if (is_active_pane) sync_omnibar_from_active_tab();
        }
    }

    auto* tab = pane.active_tab();
    if (tab == nullptr) {
        ImGui::EndChild();
        ImGui::PopID();
        return;
    }

    const auto badge = badge_for_uri(tab->current_uri);
    ImGui::TextColored(badge.fg, "[%s]", badge.label);
    if (tab->is_loading) {
        ImGui::SameLine();
        ImGui::TextDisabled("(Loading...)");
    }

    // Dedicated interactive Knowledge Graph View when showing xanadu://graph
    if (tab->current_uri.scheme == net::Scheme::Xanadu && tab->current_uri.host == "graph") {
        ImGui::Separator();
        std::string graph_open_uri;
        graph_canvas_.render(
            workspace_.knowledge_graph_mut(),
            [&](const std::string& uri) { graph_open_uri = uri; },
            [this]() { (void)workspace_.rebuild_knowledge_graph(); });
        ImGui::EndChild();
        ImGui::PopID();

        if (!graph_open_uri.empty()) {
            const std::size_t target_pane = (workspace_.panes().size() > 1)
                ? ((pane_idx + 1) % workspace_.panes().size())
                : pane_idx;
            workspace_.navigate_tab(
                target_pane, workspace_.panes()[target_pane].active_tab_index(), graph_open_uri, true);
            workspace_.set_active_pane_index(target_pane);
            sync_omnibar_from_active_tab();
        }
        return;
    }

    if (tab->pending_tofu_mismatch.has_value()) {
        const auto& mm = *tab->pending_tofu_mismatch;
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.32f, 0.10f, 0.10f, 1.0f));
        ImGui::BeginChild("##TofuWarning", ImVec2(0.0f, 92.0f), ImGuiChildFlags_Borders);
        ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.72f, 1.0f),
            "WARNING: Gemini TOFU certificate changed for %s:%u",
            mm.observed.host.c_str(), mm.observed.port);
        if (mm.expected.has_value()) {
            ImGui::TextDisabled("Pinned:   %.32s...", mm.expected->fingerprint_sha256.c_str());
        }
        ImGui::TextDisabled("Observed: %.32s...", mm.observed.fingerprint_sha256.c_str());
        if (ImGui::Button("Trust New Certificate & Reload")) {
            workspace_.approve_tofu_and_reload(pane_idx, pane.active_tab_index());
        }
        ImGui::SameLine();
        if (ImGui::Button("Dismiss")) {
            tab->pending_tofu_mismatch.reset();
        }
        ImGui::EndChild();
        ImGui::PopStyleColor();
    }

    if (tab->pending_gemini_input.has_value()) {
        const auto& [status_code, prompt] = *tab->pending_gemini_input;
        ImGui::TextWrapped("Gemini Input (%d): %s", status_code, prompt.c_str());
        char input_buf[512];
        copy_to_buf(input_buf, sizeof(input_buf), tab->gemini_input_buf);
        const ImGuiInputTextFlags flags = ImGuiInputTextFlags_EnterReturnsTrue |
            (status_code == 11 ? ImGuiInputTextFlags_Password : 0);
        ImGui::SetNextItemWidth(-70.0f);
        const bool submitted = ImGui::InputText("##GemInput", input_buf, sizeof(input_buf), flags);
        tab->gemini_input_buf = input_buf;
        ImGui::SameLine();
        if (submitted || ImGui::Button("Submit")) {
            workspace_.submit_gemini_input(pane_idx, pane.active_tab_index(), tab->gemini_input_buf);
            if (is_active_pane) sync_omnibar_from_active_tab();
        }
    }

    if (tab->selection_range.has_value() && tab->document) {
        ImGui::SameLine();
        ImGui::SmallButton("Drag Transclusion");
        if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
            auto spans_res = tab->document->piece_table().resolve_to_origin_spans(*tab->selection_range);
            if (spans_res.is_ok() && !spans_res.value().empty()) {
                const auto& first_span = spans_res.value().front();
                TransclusionDragPayload payload;
                payload.source_doc_id = first_span.doc_id.value;
                payload.byte_offset = first_span.byte_offset;
                payload.byte_length = first_span.byte_length;
                if (auto preview = tab->document->text_slice(*tab->selection_range); preview.is_ok()) {
                    payload.preview_text = preview.value().substr(0, 64);
                }
                active_drag_payload_ = payload;
                int dummy = 1;
                ImGui::SetDragDropPayload(kTransclusionDndType, &dummy, sizeof(dummy));
                ImGui::Text("Transclude: \"%s...\"", payload.preview_text.c_str());
            }
            ImGui::EndDragDropSource();
        }
    }
    if (active_image_crop_.has_value() && active_image_crop_->pane_idx == pane_idx &&
        !active_image_crop_->dragging && active_image_crop_->crop.is_valid()) {
        ImGui::SameLine();
        ImGui::SmallButton("Drag Image Crop");
        if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
            int dummy = 1;
            ImGui::SetDragDropPayload(kImageTransclusionDndType, &dummy, sizeof(dummy));
            ImGui::Text("Transclude Image Crop (%.0f%% x %.0f%%)",
                        static_cast<double>(active_image_crop_->crop.w * 100.0f),
                        static_cast<double>(active_image_crop_->crop.h * 100.0f));
            ImGui::EndDragDropSource();
        }
    }
    ImGui::Separator();

    const float footer_reserve = (tab->document && tab->document->is_mutable()) ? 36.0f : 0.0f;
    ImGui::BeginChild("##DocScroll", ImVec2(0.0f, -footer_reserve), ImGuiChildFlags_None,
                      ImGuiWindowFlags_HorizontalScrollbar);

    if (tab->pending_scroll_target_y.has_value()) {
        ImGui::SetScrollY(*tab->pending_scroll_target_y);
        tab->pending_scroll_target_y.reset();
    }

    const ImVec2 win_pos = ImGui::GetWindowPos();
    const ImVec2 win_size = ImGui::GetWindowSize();
    tab->viewport_geom = layout::PaneViewportGeometry{
        layout::Rect{win_pos.x, win_pos.y, win_size.x, win_size.y},
        ImGui::GetScrollY()
    };

    tab->ensure_layout_up_to_date(
        workspace_.layout_engine(),
        font_manager_,
        std::max(120.0f, win_size.x - 16.0f),
        workspace_.settings().layer_mask(),
        workspace_.settings().reader_hide_chrome,
        workspace_.make_image_size_provider(),
        workspace_.image_cache_epoch());

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(std::max(1.0f, win_size.x - 16.0f), std::max(1.0f, tab->layout_cache.total_height)));

    if (tab->document && tab->document->is_mutable() && ImGui::BeginDragDropTarget()) {
        if (ImGui::AcceptDragDropPayload(kTransclusionDndType) != nullptr && active_drag_payload_.has_value()) {
            const core::SpanRef foreign{
                core::DocumentId{active_drag_payload_->source_doc_id},
                active_drag_payload_->byte_offset,
                active_drag_payload_->byte_length
            };
            (void)workspace_.transclude_into_tab(pane_idx, pane.active_tab_index(), foreign);
            active_drag_payload_.reset();
        }
        if (ImGui::AcceptDragDropPayload(kImageTransclusionDndType) != nullptr && active_image_crop_.has_value()) {
            const core::ImageSpanRef img_ref{
                core::DocumentId{active_image_crop_->origin_doc_id},
                active_image_crop_->image_uri,
                active_image_crop_->crop
            };
            (void)workspace_.transclude_image_into_tab(
                pane_idx, pane.active_tab_index(), img_ref, active_image_crop_->alt_text);
            active_image_crop_.reset();
        }
        ImGui::EndDragDropTarget();
    }

    for (const auto& dec : tab->layout_cache.decorations) {
        const ImVec2 p0(origin.x + dec.doc_rect.x, origin.y + dec.doc_rect.y);
        const ImVec2 p1(origin.x + dec.doc_rect.right(), origin.y + dec.doc_rect.bottom());
        if (p1.y < win_pos.y || p0.y > win_pos.y + win_size.y) continue;
        if (dec.fill_rgba != 0) dl->AddRectFilled(p0, p1, rgba_to_imu32(dec.fill_rgba), 3.0f);
        if (dec.border_rgba != 0 && dec.border_thickness > 0.0f) {
            dl->AddRect(p0, p1, rgba_to_imu32(dec.border_rgba), 3.0f, 0, dec.border_thickness);
        }
    }

    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const bool win_hovered = ImGui::IsWindowHovered();
    bool pointer_on_image = false;

    for (const auto& img : tab->layout_cache.images) {
        const ImVec2 p0(origin.x + img.doc_rect.x, origin.y + img.doc_rect.y);
        const ImVec2 p1(origin.x + img.doc_rect.right(), origin.y + img.doc_rect.bottom());
        if (p1.y < win_pos.y || p0.y > win_pos.y + win_size.y) continue;

        const auto decoded = workspace_.image_cache()
            ? workspace_.image_cache()->get(img.image_uri)
            : nullptr;
        if (decoded) {
            const ImTextureID tex = texture_cache_.get_or_upload(img.image_uri, *decoded);
            if (tex != ImTextureID_Invalid) {
                const ImVec2 uv0(img.uv_crop.x, img.uv_crop.y);
                const ImVec2 uv1(img.uv_crop.x + img.uv_crop.w, img.uv_crop.y + img.uv_crop.h);
                dl->AddImage(tex, p0, p1, uv0, uv1);
            }
        } else {
            workspace_.request_image_load(*tab, img.image_uri);
            const std::string label = "[IMG] " + (img.alt_text.empty() ? img.image_uri : img.alt_text);
            ImFont* font = font_manager_.font_for_role(layout::FontRole::Monospace);
            const float fsz = font_manager_.font_size_for_role(layout::FontRole::Monospace);
            dl->AddText(font, fsz, ImVec2(p0.x + 8.0f, p0.y + 8.0f), IM_COL32(139, 148, 158, 255),
                        label.data(), label.data() + label.size());
        }

        const bool hovered_img = win_hovered && mouse.x >= p0.x && mouse.x <= p1.x &&
                                 mouse.y >= p0.y && mouse.y <= p1.y;
        if (hovered_img) {
            pointer_on_image = true;
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && tab->document) {
                const float u = std::clamp((mouse.x - p0.x) / std::max(1.0f, img.doc_rect.w), 0.0f, 1.0f);
                const float v = std::clamp((mouse.y - p0.y) / std::max(1.0f, img.doc_rect.h), 0.0f, 1.0f);
                ImageCropSelection sel;
                sel.pane_idx = pane_idx;
                sel.origin_doc_id = tab->document->id().value;
                sel.image_uri = img.image_uri;
                sel.alt_text = img.alt_text;
                sel.dragging = true;
                sel.start_u = u;
                sel.start_v = v;
                sel.crop = {u, v, 0.01f, 0.01f};
                active_image_crop_ = std::move(sel);
            }
        }
        if (active_image_crop_.has_value() && active_image_crop_->pane_idx == pane_idx &&
            active_image_crop_->image_uri == img.image_uri) {
            if (active_image_crop_->dragging) {
                if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                    const float cur_u = std::clamp((mouse.x - p0.x) / std::max(1.0f, img.doc_rect.w), 0.0f, 1.0f);
                    const float cur_v = std::clamp((mouse.y - p0.y) / std::max(1.0f, img.doc_rect.h), 0.0f, 1.0f);
                    const float x0 = std::min(active_image_crop_->start_u, cur_u);
                    const float y0 = std::min(active_image_crop_->start_v, cur_v);
                    const float w = std::max(0.02f, std::fabs(cur_u - active_image_crop_->start_u));
                    const float h = std::max(0.02f, std::fabs(cur_v - active_image_crop_->start_v));
                    active_image_crop_->crop = {x0, y0, std::min(w, 1.0f - x0), std::min(h, 1.0f - y0)};
                } else {
                    active_image_crop_->dragging = false;
                }
            }
            const layout::Rect sub = layout::project_image_crop_rect(img.doc_rect, active_image_crop_->crop);
            dl->AddRectFilled(
                ImVec2(origin.x + sub.x, origin.y + sub.y),
                ImVec2(origin.x + sub.right(), origin.y + sub.bottom()),
                IM_COL32(88, 166, 255, 65), 2.0f);
            dl->AddRect(
                ImVec2(origin.x + sub.x, origin.y + sub.y),
                ImVec2(origin.x + sub.right(), origin.y + sub.bottom()),
                IM_COL32(121, 192, 255, 240), 2.0f, 0, 2.0f);
        }
    }

    if (tab->selection_range.has_value() && !tab->selection_range->empty()) {
        const auto sel_rects = tab->layout_cache.span_rects.rects_for_logical_range(*tab->selection_range, font_manager_);
        for (const auto& r : sel_rects) {
            dl->AddRectFilled(
                ImVec2(origin.x + r.x, origin.y + r.y),
                ImVec2(origin.x + r.right(), origin.y + r.bottom()),
                IM_COL32(88, 166, 255, 85), 2.0f);
        }
    }

    std::string clicked_href;
    std::optional<core::AnnotationId> clicked_elem_id;

    for (const auto& run : tab->layout_cache.text_runs) {
        const ImVec2 p0(origin.x + run.doc_rect.x, origin.y + run.doc_rect.y);
        const ImVec2 p1(origin.x + run.doc_rect.right(), origin.y + run.doc_rect.bottom());
        if (p1.y < win_pos.y || p0.y > win_pos.y + win_size.y) continue;

        ImFont* font = font_manager_.font_for_role(run.font_role);
        const float font_sz = font_manager_.font_size_for_role(run.font_role);
        const ImU32 col = rgba_to_imu32(run.rgba_color);
        dl->AddText(font, font_sz, p0, col, run.text.data(), run.text.data() + run.text.size());
        if (run.underline) dl->AddLine(ImVec2(p0.x, p1.y - 2.0f), ImVec2(p1.x, p1.y - 2.0f), col, 1.0f);

        if (win_hovered && mouse.x >= p0.x && mouse.x <= p1.x && mouse.y >= p0.y && mouse.y <= p1.y) {
            if (!run.href.empty()) {
                ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                if (ImGui::IsMouseReleased(ImGuiMouseButton_Left) &&
                    (!tab->selection_range.has_value() || tab->selection_range->empty())) {
                    clicked_href = run.href;
                }
            }
            if (run.element_annotation_id.has_value() && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                clicked_elem_id = run.element_annotation_id;
            }
        }
    }

    // Vim 'f' link-hint badge overlay on the active pane
    if (is_active_pane && vim_nav_.mode() == ext::VimMode::HintFollow) {
        const std::string_view prefix = vim_nav_.hint_input();
        for (const auto& hint : vim_nav_.active_hints()) {
            if (!hint.label.starts_with(prefix)) continue;
            std::string upper_label = hint.label;
            for (char& c : upper_label) {
                c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            }
            const ImVec2 hp(origin.x + hint.doc_rect.x, origin.y + hint.doc_rect.y);
            const ImVec2 badge_sz(static_cast<float>(upper_label.size()) * 9.0f + 8.0f, 17.0f);
            dl->AddRectFilled(hp, ImVec2(hp.x + badge_sz.x, hp.y + badge_sz.y), IM_COL32(240, 180, 41, 245), 3.0f);
            dl->AddRect(hp, ImVec2(hp.x + badge_sz.x, hp.y + badge_sz.y), IM_COL32(20, 24, 30, 255), 3.0f, 0, 1.2f);
            dl->AddText(ImVec2(hp.x + 4.0f, hp.y + 1.0f), IM_COL32(16, 20, 26, 255),
                        upper_label.data(), upper_label.data() + upper_label.size());
        }
    }

    if (win_hovered && !pointer_on_image && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        tab->selection_anchor = tab->layout_cache.span_rects.hit_test_byte_offset(
            mouse.x - origin.x, mouse.y - origin.y, font_manager_);
        tab->selection_range.reset();
    } else if (tab->selection_anchor.has_value() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 4.0f)) {
        const auto cur = tab->layout_cache.span_rects.hit_test_byte_offset(
            mouse.x - origin.x, mouse.y - origin.y, font_manager_);
        if (cur.has_value()) {
            const std::uint32_t a = std::min(*tab->selection_anchor, *cur);
            const std::uint32_t b = std::max(*tab->selection_anchor, *cur);
            if (a < b) tab->selection_range = core::LogicalRange{a, b};
        }
    }

    ImGui::EndChild();

    if (tab->document && tab->document->is_mutable()) {
        char note_buf[512]{};
        copy_to_buf(note_buf, sizeof(note_buf), tab->note_append_input);
        ImGui::SetNextItemWidth(std::max(80.0f, ImGui::GetContentRegionAvail().x - 68.0f));
        const bool submitted = ImGui::InputTextWithHint(
            "##NoteAppend", "Append note text...", note_buf, sizeof(note_buf), ImGuiInputTextFlags_EnterReturnsTrue);
        tab->note_append_input = note_buf;
        ImGui::SameLine();
        if ((submitted || ImGui::Button("Add")) && !tab->note_append_input.empty()) {
            (void)tab->document->insert_utf8(tab->document->byte_length(), tab->note_append_input + "\n");
            tab->note_append_input.clear();
            if (workspace_.link_store() != nullptr) {
                (void)workspace_.link_store()->save_xanadu_document(*tab->document);
            }
        }
    }

    ImGui::EndChild();
    ImGui::PopID();

    if (clicked_elem_id.has_value() && tab->js_context) {
        const auto js_res = tab->js_context->dispatch_event(*clicked_elem_id, "click");
        tab->last_js_stats = js_res.stats;
    }
    if (!clicked_href.empty()) {
        workspace_.navigate_tab(pane_idx, pane.active_tab_index(), clicked_href, true);
        if (is_active_pane) sync_omnibar_from_active_tab();
    }
}

void XanaduApp::render_status_bar() {
    const auto* active = workspace_.active_tab();
    if (active == nullptr) return;

    const char* tor_mode_label = "AUTO-ONION";
    std::uint64_t epoch = 1;
    if (const auto& pm = workspace_.privacy_manager(); pm != nullptr) {
        epoch = pm->current_isolation_epoch();
        switch (pm->routing_mode()) {
            case privacy::RoutingMode::Direct: tor_mode_label = "DIRECT"; break;
            case privacy::RoutingMode::AutoOnion: tor_mode_label = "AUTO-ONION"; break;
            case privacy::RoutingMode::TorOnly: tor_mode_label = "TOR-ONLY"; break;
        }
    }

    std::string vim_str;
    if (vim_nav_.enabled()) {
        if (vim_nav_.mode() == ext::VimMode::HintFollow) {
            vim_str = " [HINT:" + std::string(vim_nav_.hint_input()) + "]";
        } else if (!vim_nav_.pending_keys().empty()) {
            vim_str = " [VIM:" + std::string(vim_nav_.pending_keys()) + "]";
        } else {
            vim_str = " [VIM]";
        }
    }

    std::string span_str = active->document ? active->document->id().value : "(empty)";
    if (active->document && active->selection_range.has_value()) {
        span_str += " [" + std::to_string(active->selection_range->start_byte) + ".." +
                    std::to_string(active->selection_range->end_byte) + "]";
    }
    const double js_kb = static_cast<double>(active->last_js_stats.memory_used_bytes) / 1024.0;
    ImGui::Text("[%s E%llu]%s  |  Span: %s  |  QuickJS: %.1f KiB (%.2f ms)  |  %s",
        tor_mode_label, static_cast<unsigned long long>(epoch), vim_str.c_str(),
        span_str.c_str(), js_kb, active->last_js_stats.last_exec_ms, active->status_message.c_str());
}

void XanaduApp::render_frame() {
    if (workspace_.tick() > 0) {
        sync_omnibar_from_active_tab();
    }

    const ImGuiIO& io = ImGui::GetIO();
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_K)) command_palette_.open();
    if (io.KeyCtrl && io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_F)) {
        inspector_open_ = true;
        workspace_.navigate_active_tab("xanadu://search", true);
        sync_omnibar_from_active_tab();
    }
    if (io.KeyCtrl && io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_G)) {
        workspace_.navigate_active_tab("xanadu://graph", true);
        graph_canvas_.request_fit();
        sync_omnibar_from_active_tab();
    }
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_T)) {
        (void)workspace_.new_tab_in_pane(workspace_.active_pane_index());
        sync_omnibar_from_active_tab();
    }

    handle_vim_input();

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::Begin("##XanaduMainShell", nullptr,
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoBringToFrontOnFocus);

    render_omnibar();
    ImGui::Separator();

    const float status_h = 26.0f;
    const float inspector_w = inspector_open_ ? 300.0f : 0.0f;
    const ImVec2 canvas_origin = ImGui::GetCursorScreenPos();
    const float canvas_w = std::max(200.0f, ImGui::GetContentRegionAvail().x - inspector_w);
    const float canvas_h = std::max(100.0f, ImGui::GetContentRegionAvail().y - status_h - 6.0f);

    ImGui::BeginChild("##TranspointingCanvas", ImVec2(canvas_w, canvas_h), ImGuiChildFlags_None);
    const float bridge_gutter = 44.0f;
    const auto& panes = workspace_.panes();
    const float total_gutters = panes.size() > 1 ? bridge_gutter * static_cast<float>(panes.size() - 1) : 0.0f;
    const float pane_w = std::max(160.0f, (canvas_w - total_gutters) / static_cast<float>(std::max<std::size_t>(1, panes.size())));

    for (std::size_t i = 0; i < panes.size(); ++i) {
        if (i > 0) ImGui::SameLine(0.0f, bridge_gutter);
        render_pane(i, pane_w);
    }
    ImGui::EndChild();

    if (inspector_open_) {
        ImGui::SameLine();
        inspector_panel_.render(inspector_open_, workspace_, [this](const std::string& uri) {
            workspace_.navigate_active_tab(uri, true);
            sync_omnibar_from_active_tab();
        }, texture_cache_);
    }

    if (workspace_.link_store() != nullptr) {
        bridge_renderer_.render_bridges(
            workspace_.panes(), *workspace_.link_store(), font_manager_,
            canvas_origin, ImVec2(canvas_origin.x + canvas_w, canvas_origin.y + canvas_h),
            workspace_.active_diff());
    }

    ImGui::Separator();
    render_status_bar();

    if (command_palette_.is_open()) {
        command_palette_.render(workspace_.command_bus());
    }

    ImGui::End();
}

int XanaduApp::run() {
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }

    SDL_Window* window = SDL_CreateWindow(
        "xanadu-browser", 1360, 820, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (window == nullptr) {
        SDL_Quit();
        return 1;
    }

    SDL_Renderer* renderer = SDL_CreateRenderer(window, nullptr);
    if (renderer == nullptr) {
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }
    SDL_SetRenderVSync(renderer, 1);
    texture_cache_.set_renderer(renderer);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;

    apply_xanadu_dark_theme();
    font_manager_.load_fonts();

    ImGui_ImplSDL3_InitForSDLRenderer(window, renderer);
    ImGui_ImplSDLRenderer3_Init(renderer);

    workspace_.restore_session_or_default();
    (void)workspace_.load_extensions_from_directory("extensions");
    register_commands();
    sync_omnibar_from_active_tab();

    bool running = true;
    while (running) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            ImGui_ImplSDL3_ProcessEvent(&event);
            if (event.type == SDL_EVENT_QUIT) running = false;
            if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED &&
                event.window.windowID == SDL_GetWindowID(window)) {
                running = false;
            }
        }

        ImGui_ImplSDLRenderer3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();

        render_frame();

        ImGui::Render();
        SDL_SetRenderDrawColor(renderer, 14, 17, 22, 255);
        SDL_RenderClear(renderer);
        ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), renderer);
        SDL_RenderPresent(renderer);
    }

    texture_cache_.set_renderer(nullptr);
    ImGui_ImplSDLRenderer3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();

    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}

} // namespace xanadu::ui
