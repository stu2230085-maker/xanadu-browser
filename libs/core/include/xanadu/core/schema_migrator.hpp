#pragma once

#include <xanadu/core/span.hpp>
#include <xanadu/foundation/result.hpp>

#include <cstdint>
#include <variant>

struct sqlite3;

namespace xanadu::core {

// Unified forward-compatible SQLite schema migrator (PRAGMA user_version).
// Shared by LinkStore, SessionStore, SearchIndex, TofuCertStore, and SnapshotStore.
class SchemaMigrator {
public:
    static constexpr int kCurrentVersion = 4;

    [[nodiscard]] static Result<int, CoreError> migrate(sqlite3* db);
    [[nodiscard]] static Result<int, CoreError> current_version(sqlite3* db);
    [[nodiscard]] static bool has_fts5_support(sqlite3* db) noexcept;
};

} // namespace xanadu::core
