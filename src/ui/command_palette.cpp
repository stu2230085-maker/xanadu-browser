#include "ui/command_palette.hpp"

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <string>

namespace xanadu::ui {

namespace {

bool icontains(std::string_view haystack, std::string_view needle) {
    if (needle.empty()) return true;
    auto to_low = [](std::string_view sv) {
        std::string s(sv);
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
        return s;
    };
    return to_low(haystack).find(to_low(needle)) != std::string::npos;
}

} // namespace

void CommandPalette::render(const std::vector<CommandAction>& actions) {
    if (!is_open_) {
        return;
    }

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
            "##cmd_filter", "Type a command, URL, or action...", filter_buf_, sizeof(filter_buf_),
            ImGuiInputTextFlags_EnterReturnsTrue);

        if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            close();
            ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
            return;
        }

        ImGui::Separator();
        bool executed_first = false;

        for (const auto& act : actions) {
            if (!icontains(act.label, filter_buf_)) {
                continue;
            }
            const bool clicked = ImGui::Selectable(act.label.c_str());
            if (!act.shortcut.empty()) {
                ImGui::SameLine(ImGui::GetContentRegionAvail().x - 60.0f);
                ImGui::TextDisabled("%s", act.shortcut.c_str());
            }
            if (clicked || (enter_pressed && !executed_first)) {
                executed_first = true;
                if (act.callback) {
                    act.callback();
                }
                close();
                ImGui::CloseCurrentPopup();
                break;
            }
        }

        ImGui::EndPopup();
    }
}

} // namespace xanadu::ui
