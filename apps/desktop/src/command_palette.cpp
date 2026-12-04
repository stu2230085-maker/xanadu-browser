#include "command_palette.hpp"

#include <imgui.h>

namespace xanadu::ui {

void CommandPalette::render(const engine::CommandBus& bus) {
    if (!is_open_) return;

    ImGui::OpenPopup("##XanaduCommandPalette");
    const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.35f));
    ImGui::SetNextWindowSize(ImVec2(520.0f, 340.0f), ImGuiCond_Appearing);

    if (ImGui::BeginPopupModal("##XanaduCommandPalette", &is_open_,
            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize)) {

        ImGui::TextUnformatted("Command Palette (Ctrl+K)");
        if (just_opened_) {
            ImGui::SetKeyboardFocusHere();
            just_opened_ = false;
        }
        ImGui::SetNextItemWidth(-1.0f);
        const bool enter_pressed = ImGui::InputTextWithHint(
            "##cmd_filter", "Type a command or action...", filter_buf_, sizeof(filter_buf_),
            ImGuiInputTextFlags_EnterReturnsTrue);

        if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            close();
            ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
            return;
        }

        ImGui::Separator();
        bool executed_first = false;
        for (const auto* cmd : bus.filter(filter_buf_)) {
            const bool clicked = ImGui::Selectable(cmd->label.c_str());
            if (!cmd->shortcut.empty()) {
                ImGui::SameLine(ImGui::GetContentRegionAvail().x - 70.0f);
                ImGui::TextDisabled("%s", cmd->shortcut.c_str());
            }
            if (clicked || (enter_pressed && !executed_first)) {
                executed_first = true;
                if (cmd->callback) cmd->callback();
                close();
                ImGui::CloseCurrentPopup();
                break;
            }
        }

        ImGui::EndPopup();
    }
}

} // namespace xanadu::ui
