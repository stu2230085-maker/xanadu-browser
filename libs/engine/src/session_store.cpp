#include <xanadu/engine/session_store.hpp>

#include <sqlite3.h>

namespace xanadu::engine {

namespace {

struct StmtGuard {
    sqlite3_stmt* stmt{nullptr};
    ~StmtGuard() {
        if (stmt != nullptr) sqlite3_finalize(stmt);
    }
};

constexpr const char* kSessionSchemaSql = R"SQL(
PRAGMA journal_mode = WAL;
PRAGMA synchronous = NORMAL;

CREATE TABLE IF NOT EXISTS session_meta (
    id                INTEGER PRIMARY KEY CHECK (id = 1),
    pane_count        INTEGER NOT NULL,
    active_pane_index INTEGER NOT NULL
);

CREATE TABLE IF NOT EXISTS session_tabs (
    seq               INTEGER PRIMARY KEY AUTOINCREMENT,
    pane_index        INTEGER NOT NULL,
    tab_index         INTEGER NOT NULL,
    canonical_uri     TEXT    NOT NULL,
    is_active_in_pane INTEGER NOT NULL
);
)SQL";

} // namespace

struct SessionStore::Impl {
    sqlite3* db{nullptr};

    ~Impl() {
        if (db != nullptr) sqlite3_close(db);
    }

    bool exec_sql(const char* sql) const noexcept {
        char* err = nullptr;
        const int rc = sqlite3_exec(db, sql, nullptr, nullptr, &err);
        if (err != nullptr) sqlite3_free(err);
        return rc == SQLITE_OK;
    }
};

SessionStore::SessionStore(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
SessionStore::~SessionStore() = default;
SessionStore::SessionStore(SessionStore&&) noexcept = default;
SessionStore& SessionStore::operator=(SessionStore&&) noexcept = default;

Result<SessionStore, core::CoreError> SessionStore::open(const std::filesystem::path& db_path) {
    auto impl = std::make_unique<Impl>();
    const std::string path_str = db_path.string();
    const int rc = sqlite3_open_v2(
        path_str.c_str(),
        &impl->db,
        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
        nullptr);
    if (rc != SQLITE_OK || impl->db == nullptr || !impl->exec_sql(kSessionSchemaSql)) {
        return make_err(core::CoreError::DatabaseError);
    }
    return SessionStore(std::move(impl));
}

Result<std::monostate, core::CoreError> SessionStore::save_session(const SessionSnapshot& snapshot) {
    if (!impl_->exec_sql("BEGIN IMMEDIATE;")) {
        return make_err(core::CoreError::DatabaseError);
    }

    auto rollback = [this]() -> Result<std::monostate, core::CoreError> {
        impl_->exec_sql("ROLLBACK;");
        return make_err(core::CoreError::DatabaseError);
    };

    {
        StmtGuard meta;
        if (sqlite3_prepare_v2(impl_->db,
                "INSERT OR REPLACE INTO session_meta (id, pane_count, active_pane_index) VALUES (1, ?, ?);",
                -1, &meta.stmt, nullptr) != SQLITE_OK) {
            return rollback();
        }
        sqlite3_bind_int64(meta.stmt, 1, static_cast<sqlite3_int64>(snapshot.pane_count));
        sqlite3_bind_int64(meta.stmt, 2, static_cast<sqlite3_int64>(snapshot.active_pane_index));
        if (sqlite3_step(meta.stmt) != SQLITE_DONE) return rollback();
    }

    if (!impl_->exec_sql("DELETE FROM session_tabs;")) {
        return rollback();
    }

    {
        StmtGuard ins;
        if (sqlite3_prepare_v2(impl_->db,
                "INSERT INTO session_tabs (pane_index, tab_index, canonical_uri, is_active_in_pane) "
                "VALUES (?, ?, ?, ?);",
                -1, &ins.stmt, nullptr) != SQLITE_OK) {
            return rollback();
        }
        for (const auto& t : snapshot.tabs) {
            sqlite3_reset(ins.stmt);
            sqlite3_clear_bindings(ins.stmt);
            sqlite3_bind_int64(ins.stmt, 1, static_cast<sqlite3_int64>(t.pane_index));
            sqlite3_bind_int64(ins.stmt, 2, static_cast<sqlite3_int64>(t.tab_index));
            sqlite3_bind_text(ins.stmt, 3, t.canonical_uri.data(), static_cast<int>(t.canonical_uri.size()), SQLITE_TRANSIENT);
            sqlite3_bind_int(ins.stmt, 4, t.is_active_in_pane ? 1 : 0);
            if (sqlite3_step(ins.stmt) != SQLITE_DONE) return rollback();
        }
    }

    if (!impl_->exec_sql("COMMIT;")) return rollback();
    return std::monostate{};
}

Result<SessionSnapshot, core::CoreError> SessionStore::load_session() const {
    SessionSnapshot snap;
    {
        StmtGuard qm;
        if (sqlite3_prepare_v2(impl_->db,
                "SELECT pane_count, active_pane_index FROM session_meta WHERE id = 1;",
                -1, &qm.stmt, nullptr) != SQLITE_OK) {
            return make_err(core::CoreError::DatabaseError);
        }
        const int rc = sqlite3_step(qm.stmt);
        if (rc == SQLITE_DONE) {
            return make_err(core::CoreError::NotFound);
        }
        if (rc != SQLITE_ROW) {
            return make_err(core::CoreError::DatabaseError);
        }
        snap.pane_count = static_cast<std::size_t>(sqlite3_column_int64(qm.stmt, 0));
        snap.active_pane_index = static_cast<std::size_t>(sqlite3_column_int64(qm.stmt, 1));
    }

    {
        StmtGuard qt;
        if (sqlite3_prepare_v2(impl_->db,
                "SELECT pane_index, tab_index, canonical_uri, is_active_in_pane "
                "FROM session_tabs ORDER BY pane_index, tab_index;",
                -1, &qt.stmt, nullptr) != SQLITE_OK) {
            return make_err(core::CoreError::DatabaseError);
        }
        int rc = SQLITE_OK;
        while ((rc = sqlite3_step(qt.stmt)) == SQLITE_ROW) {
            SavedTabEntry e;
            e.pane_index = static_cast<std::size_t>(sqlite3_column_int64(qt.stmt, 0));
            e.tab_index = static_cast<std::size_t>(sqlite3_column_int64(qt.stmt, 1));
            const unsigned char* raw = sqlite3_column_text(qt.stmt, 2);
            const int len = sqlite3_column_bytes(qt.stmt, 2);
            if (raw != nullptr && len > 0) {
                e.canonical_uri.assign(reinterpret_cast<const char*>(raw), static_cast<std::size_t>(len));
            }
            e.is_active_in_pane = (sqlite3_column_int(qt.stmt, 3) != 0);
            snap.tabs.push_back(std::move(e));
        }
        if (rc != SQLITE_DONE) {
            return make_err(core::CoreError::DatabaseError);
        }
    }
    return snap;
}

} // namespace xanadu::engine
