#pragma once

#include <xanadu/engine/command_bus.hpp>

namespace xanadu::ui {

class CommandPalette {
public:
    void open() noexcept {
        is_open_ = true;
        just_opened_ = true;
        filter_buf_[0] = '\0';
    }
    void close() noexcept { is_open_ = false; }
    [[nodiscard]] bool is_open() const noexcept { return is_open_; }

    void render(const engine::CommandBus& bus);

private:
    bool is_open_{false};
    bool just_opened_{false};
    char filter_buf_[256]{};
};

} // namespace xanadu::ui
