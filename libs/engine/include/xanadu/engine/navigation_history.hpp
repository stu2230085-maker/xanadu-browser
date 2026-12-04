#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace xanadu::engine {

class NavigationHistory {
public:
    void push(std::string canonical_uri);
    [[nodiscard]] bool can_go_back() const noexcept;
    [[nodiscard]] bool can_go_forward() const noexcept;

    [[nodiscard]] std::optional<std::string> go_back();
    [[nodiscard]] std::optional<std::string> go_forward();

    [[nodiscard]] std::optional<std::string_view> current() const noexcept;
    [[nodiscard]] std::size_t size() const noexcept { return entries_.size(); }
    void clear() noexcept { entries_.clear(); index_ = -1; }

private:
    std::vector<std::string> entries_;
    int index_{-1};
};

} // namespace xanadu::engine
