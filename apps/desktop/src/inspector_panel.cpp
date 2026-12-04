#include "inspector_panel.hpp"

#include <imgui.h>

namespace xanadu::ui {

void InspectorPanel::render(
    bool& open,
    const engine::TabState* active_tab,
    const core::LinkStore& link_store,
    engine::WorkspaceSettings& settings,
    const NavigateCallback& on_open_uri) const {

    if (!open) return;

    ImGui::BeginChild("##InspectorPanel", ImVec2(280.0f, 0.0f), ImGuiChildFlags_Borders);
    ImGui::TextUnformatted("Xanadu Inspector");
    ImGui::Separator();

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

    if (ImGui::CollapsingHeader("Backlinks", ImGuiTreeNodeFlags_DefaultOpen)) {
        if (active_tab != nullptr && active_tab->document != nullptr) {
            auto bl_res = link_store.get_backlinks(active_tab->document->id());
            if (bl_res.is_ok() && !bl_res.value().empty()) {
                for (const auto& rec : bl_res.value()) {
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

    if (ImGui::CollapsingHeader("Local xanadu:// Notes", ImGuiTreeNodeFlags_DefaultOpen)) {
        if (auto notes = link_store.list_xanadu_documents(); notes.is_ok() && !notes.value().empty()) {
            for (const auto& uri : notes.value()) {
                if (ImGui::Selectable(uri.c_str()) && on_open_uri) {
                    on_open_uri(uri);
                }
            }
        } else {
            ImGui::TextDisabled("No saved notes yet.");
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
