#include <xanadu/engine/command_bus.hpp>

#include <algorithm>
#include <cctype>

namespace xanadu::engine {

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

void CommandBus::register_command(CommandEntry entry) {
    for (auto& existing : commands_) {
        if (existing.id == entry.id) {
            existing = std::move(entry);
            return;
        }
    }
    commands_.push_back(std::move(entry));
}

std::vector<const CommandEntry*> CommandBus::filter(std::string_view query) const {
    std::vector<const CommandEntry*> out;
    for (const auto& cmd : commands_) {
        if (icontains(cmd.label, query) || icontains(cmd.id, query)) {
            out.push_back(&cmd);
        }
    }
    return out;
}

bool CommandBus::execute(std::string_view id) const {
    for (const auto& cmd : commands_) {
        if (cmd.id == id && cmd.callback) {
            cmd.callback();
            return true;
        }
    }
    return false;
}

} // namespace xanadu::engine
