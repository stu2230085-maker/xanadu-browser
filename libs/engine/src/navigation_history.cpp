#include <xanadu/engine/navigation_history.hpp>

namespace xanadu::engine {

void NavigationHistory::push(std::string canonical_uri) {
    if (index_ >= 0 && static_cast<std::size_t>(index_ + 1) < entries_.size()) {
        entries_.resize(static_cast<std::size_t>(index_ + 1));
    }
    if (!entries_.empty() && entries_.back() == canonical_uri) {
        return;
    }
    entries_.push_back(std::move(canonical_uri));
    index_ = static_cast<int>(entries_.size()) - 1;
}

bool NavigationHistory::can_go_back() const noexcept {
    return index_ > 0;
}

bool NavigationHistory::can_go_forward() const noexcept {
    return index_ >= 0 && static_cast<std::size_t>(index_ + 1) < entries_.size();
}

std::optional<std::string> NavigationHistory::go_back() {
    if (!can_go_back()) return std::nullopt;
    --index_;
    return entries_[static_cast<std::size_t>(index_)];
}

std::optional<std::string> NavigationHistory::go_forward() {
    if (!can_go_forward()) return std::nullopt;
    ++index_;
    return entries_[static_cast<std::size_t>(index_)];
}

std::optional<std::string_view> NavigationHistory::current() const noexcept {
    if (index_ < 0 || static_cast<std::size_t>(index_) >= entries_.size()) {
        return std::nullopt;
    }
    return entries_[static_cast<std::size_t>(index_)];
}

} // namespace xanadu::engine
