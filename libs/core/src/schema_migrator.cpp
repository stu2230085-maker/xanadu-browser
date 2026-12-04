#include <xanadu/core/schema_migrator.hpp>

#include <sqlite3.h>

#include <string>

namespace xanadu::core {

namespace {

bool exec_sql(sqlite3* db, const char* sql) noexcept {
    char* err = nullptr;
    const int rc = sqlite3_exec(db, sql, nullptr, nullptr, &err);
    if (err != nullptr) {
        sqlite3_free(err);
    }
    return rc == SQLITE_OK;
}

// v0 -> v1: Baseline Phase 1 & Phase 2 tables (idempotent for existing databases)
constexpr const char* kMigrateV1Sql = R"SQL(
CREATE TABLE IF NOT EXISTS links (
    link_id            INTEGER PRIMARY KEY AUTOINCREMENT,
    source_doc_id      TEXT    NOT NULL,
    source_offset      INTEGER NOT NULL,
    source_length      INTEGER NOT NULL,
    target_doc_id      TEXT    NOT NULL,
    target_offset      INTEGER NOT NULL,
    target_length      INTEGER NOT NULL,
    link_type          INTEGER NOT NULL,
    created_at_unix_ms INTEGER NOT NULL
);

CREATE INDEX IF NOT EXISTS idx_links_source ON links(source_doc_id, source_offset);
CREATE INDEX IF NOT EXISTS idx_links_target ON links(target_doc_id, target_offset);

CREATE TABLE IF NOT EXISTS origin_buffers (
    doc_id       TEXT PRIMARY KEY,
    utf8_content BLOB NOT NULL
);

CREATE TABLE IF NOT EXISTS local_documents (
    canonical_uri  TEXT PRIMARY KEY,
    title          TEXT NOT NULL,
    append_buffer  BLOB NOT NULL,
    updated_at_ms  INTEGER NOT NULL
);

CREATE TABLE IF NOT EXISTS local_pieces (
    canonical_uri  TEXT    NOT NULL REFERENCES local_documents(canonical_uri) ON DELETE CASCADE,
    seq            INTEGER NOT NULL,
    source_kind    INTEGER NOT NULL,
    origin_doc_id  TEXT    NOT NULL,
    byte_offset    INTEGER NOT NULL,
    byte_length    INTEGER NOT NULL,
    PRIMARY KEY (canonical_uri, seq)
);

CREATE TABLE IF NOT EXISTS local_annotations (
    canonical_uri  TEXT    NOT NULL REFERENCES local_documents(canonical_uri) ON DELETE CASCADE,
    seq            INTEGER NOT NULL,
    start_byte     INTEGER NOT NULL,
    end_byte       INTEGER NOT NULL,
    kind           INTEGER NOT NULL,
    layer          INTEGER NOT NULL,
    level_or_depth INTEGER NOT NULL,
    tag_name       TEXT    NOT NULL,
    dom_id         TEXT    NOT NULL,
    href           TEXT    NOT NULL,
    marker_or_note TEXT    NOT NULL,
    PRIMARY KEY (canonical_uri, seq)
);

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

// v1 -> v2: Phase 3A cross-protocol full-text search tables (FTS5 trigram + metadata)
constexpr const char* kMigrateV2DocsSql = R"SQL(
CREATE TABLE IF NOT EXISTS search_docs (
    doc_rowid     INTEGER PRIMARY KEY AUTOINCREMENT,
    doc_id        TEXT    UNIQUE NOT NULL,
    canonical_uri TEXT    NOT NULL,
    title         TEXT    NOT NULL,
    origin_kind   INTEGER NOT NULL,
    content_utf8  TEXT    NOT NULL,
    indexed_at_ms INTEGER NOT NULL
);

CREATE INDEX IF NOT EXISTS idx_search_docs_uri ON search_docs(canonical_uri);
CREATE INDEX IF NOT EXISTS idx_search_docs_origin ON search_docs(origin_kind);
)SQL";

constexpr const char* kMigrateV2Fts5Sql = R"SQL(
CREATE VIRTUAL TABLE IF NOT EXISTS search_fts USING fts5(
    title,
    content_utf8,
    content='search_docs',
    content_rowid='doc_rowid',
    tokenize='trigram'
);

CREATE TRIGGER IF NOT EXISTS trg_search_docs_ai AFTER INSERT ON search_docs BEGIN
    INSERT INTO search_fts(rowid, title, content_utf8)
    VALUES (new.doc_rowid, new.title, new.content_utf8);
END;

CREATE TRIGGER IF NOT EXISTS trg_search_docs_ad AFTER DELETE ON search_docs BEGIN
    INSERT INTO search_fts(search_fts, rowid, title, content_utf8)
    VALUES ('delete', old.doc_rowid, old.title, old.content_utf8);
END;

CREATE TRIGGER IF NOT EXISTS trg_search_docs_au AFTER UPDATE ON search_docs BEGIN
    INSERT INTO search_fts(search_fts, rowid, title, content_utf8)
    VALUES ('delete', old.doc_rowid, old.title, old.content_utf8);
    INSERT INTO search_fts(rowid, title, content_utf8)
    VALUES (new.doc_rowid, new.title, new.content_utf8);
END;
)SQL";

// v2 -> v3: Phase 3B Gemini TOFU certificate pinning table (clearnet or opted-in only)
constexpr const char* kMigrateV3TofuSql = R"SQL(
CREATE TABLE IF NOT EXISTS tofu_certs (
    host               TEXT    NOT NULL,
    port               INTEGER NOT NULL,
    fingerprint_sha256 TEXT    NOT NULL,
    subject            TEXT    NOT NULL,
    first_seen_ms      INTEGER NOT NULL,
    last_seen_ms       INTEGER NOT NULL,
    expires_at         TEXT    NOT NULL,
    PRIMARY KEY (host, port)
);
)SQL";

// v3 -> v4: Phase 3C rectangular image transclusions table
constexpr const char* kMigrateV4ImageTransclusionsSql = R"SQL(
CREATE TABLE IF NOT EXISTS image_transclusions (
    link_id        INTEGER PRIMARY KEY AUTOINCREMENT,
    source_doc_id  TEXT    NOT NULL,
    source_offset  INTEGER NOT NULL,
    image_uri      TEXT    NOT NULL,
    origin_doc_id  TEXT    NOT NULL,
    crop_x         REAL    NOT NULL,
    crop_y         REAL    NOT NULL,
    crop_w         REAL    NOT NULL,
    crop_h         REAL    NOT NULL,
    created_at_ms  INTEGER NOT NULL
);

CREATE INDEX IF NOT EXISTS idx_img_trans_source ON image_transclusions(source_doc_id);
CREATE INDEX IF NOT EXISTS idx_img_trans_origin ON image_transclusions(origin_doc_id);
)SQL";

// v4 -> v5: Phase 3D Time-Travel document snapshots (deduplicated by canonical_uri + doc_id)
constexpr const char* kMigrateV5SnapshotsSql = R"SQL(
CREATE TABLE IF NOT EXISTS document_snapshots (
    snapshot_id    INTEGER PRIMARY KEY AUTOINCREMENT,
    canonical_uri  TEXT    NOT NULL,
    doc_id         TEXT    NOT NULL,
    title          TEXT    NOT NULL,
    origin_kind    INTEGER NOT NULL,
    content_utf8   TEXT    NOT NULL,
    captured_at_ms INTEGER NOT NULL,
    UNIQUE(canonical_uri, doc_id)
);

CREATE INDEX IF NOT EXISTS idx_snapshots_uri_time ON document_snapshots(canonical_uri, captured_at_ms DESC);
)SQL";

bool set_user_version(sqlite3* db, int version) noexcept {
    const std::string sql = "PRAGMA user_version = " + std::to_string(version) + ";";
    return exec_sql(db, sql.c_str());
}

} // namespace

bool SchemaMigrator::has_fts5_support(sqlite3* db) noexcept {
    if (sqlite3_compileoption_used("ENABLE_FTS5") != 0) {
        return true;
    }
    if (db == nullptr) {
        return false;
    }
    sqlite3_stmt* stmt = nullptr;
    const int rc = sqlite3_prepare_v2(
        db, "SELECT 1 FROM pragma_module_list WHERE name = 'fts5';", -1, &stmt, nullptr);
    bool found = false;
    if (rc == SQLITE_OK && stmt != nullptr) {
        found = (sqlite3_step(stmt) == SQLITE_ROW);
    }
    if (stmt != nullptr) {
        sqlite3_finalize(stmt);
    }
    return found;
}

Result<int, CoreError> SchemaMigrator::current_version(sqlite3* db) {
    if (db == nullptr) {
        return make_err(CoreError::DatabaseError);
    }
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db, "PRAGMA user_version;", -1, &stmt, nullptr) != SQLITE_OK || stmt == nullptr) {
        return make_err(CoreError::DatabaseError);
    }
    int ver = 0;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        ver = sqlite3_column_int(stmt, 0);
    }
    sqlite3_finalize(stmt);
    return ver;
}

Result<int, CoreError> SchemaMigrator::migrate(sqlite3* db) {
    if (db == nullptr) {
        return make_err(CoreError::DatabaseError);
    }

    (void)sqlite3_busy_timeout(db, 5000);
    (void)exec_sql(db, "PRAGMA journal_mode = WAL; PRAGMA synchronous = NORMAL; PRAGMA foreign_keys = ON;");

    auto ver_res = current_version(db);
    if (ver_res.is_err()) {
        return make_err(ver_res.error());
    }
    int ver = ver_res.value();
    if (ver >= kCurrentVersion) {
        return ver;
    }

    if (!exec_sql(db, "BEGIN IMMEDIATE;")) {
        return make_err(CoreError::DatabaseError);
    }

    auto rollback = [db]() -> Result<int, CoreError> {
        (void)exec_sql(db, "ROLLBACK;");
        return make_err(CoreError::DatabaseError);
    };

    if (ver < 1) {
        if (!exec_sql(db, kMigrateV1Sql) || !set_user_version(db, 1)) {
            return rollback();
        }
        ver = 1;
    }

    if (ver < 2) {
        if (!exec_sql(db, kMigrateV2DocsSql)) {
            return rollback();
        }
        if (has_fts5_support(db)) {
            if (!exec_sql(db, kMigrateV2Fts5Sql)) {
                return rollback();
            }
        }
        if (!set_user_version(db, 2)) {
            return rollback();
        }
        ver = 2;
    }

    if (ver < 3) {
        if (!exec_sql(db, kMigrateV3TofuSql) || !set_user_version(db, 3)) {
            return rollback();
        }
        ver = 3;
    }

    if (ver < 4) {
        if (!exec_sql(db, kMigrateV4ImageTransclusionsSql) || !set_user_version(db, 4)) {
            return rollback();
        }
        ver = 4;
    }

    if (ver < 5) {
        if (!exec_sql(db, kMigrateV5SnapshotsSql) || !set_user_version(db, 5)) {
            return rollback();
        }
        ver = 5;
    }

    if (!exec_sql(db, "COMMIT;")) {
        return rollback();
    }
    return ver;
}

} // namespace xanadu::core
