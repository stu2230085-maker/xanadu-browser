#pragma once

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace xanadu::engine {

struct CommandEntry {
    std::string id;
    std::string label;
    std::string shortcut;
    std::function<void()> callback;
};

class CommandBus {
public:
    void register_command(CommandEntry entry);
    void clear() noexcept { commands_.clear(); }

    [[nodiscard]] std::vector<const CommandEntry*> filter(std::string_view query) const;
    bool execute(std::string_view id) const;

    [[nodiscard]] const std::vector<CommandEntry>& all() const noexcept { return commands_; }

private:
    std::vector<CommandEntry> commands_;
};

} // namespace xanadu::engine
