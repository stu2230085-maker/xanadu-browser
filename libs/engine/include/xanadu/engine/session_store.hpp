#pragma once

#include <xanadu/core/span.hpp>
#include <xanadu/foundation/result.hpp>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace xanadu::engine {

struct SavedTabEntry {
    std::size_t pane_index{0};
    std::size_t tab_index{0};
    std::string canonical_uri;
    bool is_active_in_pane{false};
};

struct SessionSnapshot {
    std::size_t pane_count{2};
    std::size_t active_pane_index{0};
    std::vector<SavedTabEntry> tabs;
};

// SQLite-backed session persistence for open panes and tabs (excludes ephemeral/.onion tabs by default).
class SessionStore {
public:
    static Result<SessionStore, core::CoreError> open(const std::filesystem::path& db_path);
    ~SessionStore();
    SessionStore(SessionStore&&) noexcept;
    SessionStore& operator=(SessionStore&&) noexcept;

    SessionStore(const SessionStore&) = delete;
    SessionStore& operator=(const SessionStore&) = delete;

    Result<std::monostate, core::CoreError> save_session(const SessionSnapshot& snapshot);
    [[nodiscard]] Result<SessionSnapshot, core::CoreError> load_session() const;

private:
    struct Impl;
    explicit SessionStore(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

} // namespace xanadu::engine
