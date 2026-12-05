#pragma once

#include <xanadu/layout/bridge_geometry.hpp>
#include <xanadu/layout/layout_engine.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace xanadu::ext {

enum class VimMode : std::uint8_t {
    Normal = 0,
    HintFollow = 1
};

enum class VimActionKind : std::uint8_t {
    None = 0,
    ScrollBy,
    ScrollTop,
    ScrollBottom,
    FocusNextPane,
    FocusPrevPane,
    NextTab,
    PrevTab,
    NewTab,
    CloseTab,
    GoBack,
    GoForward,
    OpenCommandPalette,
    OpenSearch,
    OpenGraph,
    NavigateHref,
    EnterHintMode,
    ExitHintMode
};

struct VimAction {
    VimActionKind kind{VimActionKind::None};
    float delta_y{0.0f};
    std::string target_href;
};

struct LinkHint {
    std::string label;
    std::string href;
    layout::Rect doc_rect;
};

// 100% Headless Vim-style keyboard navigation engine with home-row link hint generation ('f' mode).
class VimNavigator {
public:
    void set_enabled(bool enabled) noexcept;
    [[nodiscard]] bool enabled() const noexcept { return enabled_; }

    [[nodiscard]] VimMode mode() const noexcept { return mode_; }
    [[nodiscard]] std::string_view pending_keys() const noexcept { return pending_keys_; }
    [[nodiscard]] std::string_view hint_input() const noexcept { return hint_input_; }
    [[nodiscard]] const std::vector<LinkHint>& active_hints() const noexcept { return active_hints_; }

    void reset() noexcept;

    [[nodiscard]] VimAction handle_char(
        char ch,
        const layout::LayoutOutput* layout_out = nullptr,
        const layout::PaneViewportGeometry* viewport = nullptr);

    [[nodiscard]] VimAction handle_escape() noexcept;
    [[nodiscard]] VimAction handle_backspace() noexcept;

    [[nodiscard]] static std::vector<LinkHint> collect_visible_hints(
        const layout::LayoutOutput& layout_out,
        const layout::PaneViewportGeometry& viewport,
        std::size_t max_hints = 64);

private:
    bool enabled_{true};
    VimMode mode_{VimMode::Normal};
    std::string pending_keys_;
    std::string hint_input_;
    std::vector<LinkHint> active_hints_;
};

} // namespace xanadu::ext
