#pragma once

#include <functional>
#include <string>
#include <vector>

namespace xanadu::ui {

struct CommandAction {
    std::string label;
    std::string shortcut;
    std::function<void()> callback;
};

class CommandPalette {
public:
    void open() noexcept {
        is_open_ = true;
        just_opened_ = true;
        filter_buf_[0] = '\0';
    }
    void close() noexcept { is_open_ = false; }
    [[nodiscard]] bool is_open() const noexcept { return is_open_; }

    void render(const std::vector<CommandAction>& actions);

private:
    bool is_open_{false};
    bool just_opened_{false};
    char filter_buf_[256]{};
};

} // namespace xanadu::ui
