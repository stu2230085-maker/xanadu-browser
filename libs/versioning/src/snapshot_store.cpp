#include <xanadu/versioning/snapshot_store.hpp>

#include <xanadu/core/schema_migrator.hpp>

#include <sqlite3.h>

#include <chrono>
#include <mutex>

namespace xanadu::versioning {

namespace {

std::int64_t current_unix_ms() noexcept {
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    return std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
}

struct StmtGuard {
    sqlite3_stmt* stmt{nullptr};
    ~StmtGuard() {
        if (stmt != nullptr) {
            sqlite3_finalize(stmt);
        }
    }
};

std::string col_text(sqlite3_stmt* stmt, int col) {
    const unsigned char* ptr = sqlite3_column_text(stmt, col);
    const int bytes = sqlite3_column_bytes(stmt, col);
    if (ptr == nullptr || bytes <= 0) {
        return {};
    }
    return std::string(reinterpret_cast<const char*>(ptr), static_cast<std::size_t>(bytes));
}

} // namespace

struct SnapshotStore::Impl {
    sqlite3* db{nullptr};
    mutable std::mutex mutex;

    ~Impl() {
        if (db != nullptr) {
            sqlite3_close(db);
            db = nullptr;
        }
    }
};

SnapshotStore::SnapshotStore(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
SnapshotStore::~SnapshotStore() = default;
SnapshotStore::SnapshotStore(SnapshotStore&&) noexcept = default;
SnapshotStore& SnapshotStore::operator=(SnapshotStore&&) noexcept = default;

Result<SnapshotStore, VersioningError> SnapshotStore::open(const std::filesystem::path& db_path) {
    auto impl = std::make_unique<Impl>();
    const std::string path_str = db_path.string();
    const int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX;
    if (sqlite3_open_v2(path_str.c_str(), &impl->db, flags, nullptr) != SQLITE_OK || impl->db == nullptr) {
        return make_err(VersioningError::DatabaseError);
    }

    if (core::SchemaMigrator::migrate(impl->db).is_err()) {
        return make_err(VersioningError::DatabaseError);
    }

    return SnapshotStore(std::move(impl));
}

Result<CaptureResult, VersioningError> SnapshotStore::capture_snapshot(
    const core::XanaduDocument& doc,
    const privacy::DocumentPrivacyContext& privacy_ctx,
    std::int64_t now_unix_ms) {

    if (!impl_ || impl_->db == nullptr) {
        return make_err(VersioningError::DatabaseError);
    }
    if (!privacy::PersistenceGuard::allow_disk_write(privacy_ctx)) {
        return CaptureResult{SnapshotOutcome::SkippedEphemeralTor, 0};
    }

    const std::string canonical_uri = doc.canonical_uri();
    if (canonical_uri.empty()) {
        return make_err(VersioningError::InvalidArgument);
    }

    const std::string content = doc.text_all();
    // Always compute deterministic content hash doc_id for dedup (even for mutable notes!)
    const core::DocumentId snapshot_doc_id = doc.is_mutable()
        ? core::make_snapshot_doc_id(canonical_uri, content)
        : doc.id();

    const std::int64_t ts_ms = (now_unix_ms > 0) ? now_unix_ms : current_unix_ms();

    std::lock_guard<std::mutex> lock(impl_->mutex);

    // 1. Check if identical (canonical_uri, doc_id) already exists -> deduplicate
    {
        StmtGuard q;
        const char* sql =
            "SELECT snapshot_id FROM document_snapshots "
            "WHERE canonical_uri = ?1 AND doc_id = ?2 LIMIT 1;";
        if (sqlite3_prepare_v2(impl_->db, sql, -1, &q.stmt, nullptr) != SQLITE_OK) {
            return make_err(VersioningError::DatabaseError);
        }
        sqlite3_bind_text(q.stmt, 1, canonical_uri.data(), static_cast<int>(canonical_uri.size()), SQLITE_TRANSIENT);
        sqlite3_bind_text(q.stmt, 2, snapshot_doc_id.value.data(), static_cast<int>(snapshot_doc_id.value.size()), SQLITE_TRANSIENT);
        if (sqlite3_step(q.stmt) == SQLITE_ROW) {
            const std::int64_t existing_id = sqlite3_column_int64(q.stmt, 0);
            return CaptureResult{SnapshotOutcome::Deduplicated, existing_id};
        }
    }

    // 2. Insert new snapshot version
    {
        StmtGuard ins;
        const char* sql =
            "INSERT INTO document_snapshots "
            "(canonical_uri, doc_id, title, origin_kind, content_utf8, captured_at_ms) "
            "VALUES (?1, ?2, ?3, ?4, ?5, ?6);";
        if (sqlite3_prepare_v2(impl_->db, sql, -1, &ins.stmt, nullptr) != SQLITE_OK) {
            return make_err(VersioningError::DatabaseError);
        }
        const std::string& title = doc.title();
        sqlite3_bind_text(ins.stmt, 1, canonical_uri.data(), static_cast<int>(canonical_uri.size()), SQLITE_TRANSIENT);
        sqlite3_bind_text(ins.stmt, 2, snapshot_doc_id.value.data(), static_cast<int>(snapshot_doc_id.value.size()), SQLITE_TRANSIENT);
        sqlite3_bind_text(ins.stmt, 3, title.data(), static_cast<int>(title.size()), SQLITE_TRANSIENT);
        sqlite3_bind_int(ins.stmt, 4, static_cast<int>(doc.origin_kind()));
        sqlite3_bind_text(ins.stmt, 5, content.data(), static_cast<int>(content.size()), SQLITE_TRANSIENT);
        sqlite3_bind_int64(ins.stmt, 6, ts_ms);

        if (sqlite3_step(ins.stmt) != SQLITE_DONE) {
            return make_err(VersioningError::DatabaseError);
        }
        const std::int64_t new_id = sqlite3_last_insert_rowid(impl_->db);
        return CaptureResult{SnapshotOutcome::Inserted, new_id};
    }
}

Result<std::vector<SnapshotMeta>, VersioningError> SnapshotStore::list_snapshots(
    std::string_view canonical_uri,
    std::size_t limit) const {

    if (!impl_ || impl_->db == nullptr) {
        return make_err(VersioningError::DatabaseError);
    }

    std::lock_guard<std::mutex> lock(impl_->mutex);
    StmtGuard q;
    const char* sql =
        "SELECT snapshot_id, canonical_uri, doc_id, title, origin_kind, captured_at_ms, length(CAST(content_utf8 AS BLOB)) "
        "FROM document_snapshots "
        "WHERE canonical_uri = ?1 "
        "ORDER BY captured_at_ms DESC, snapshot_id DESC "
        "LIMIT ?2;";
    if (sqlite3_prepare_v2(impl_->db, sql, -1, &q.stmt, nullptr) != SQLITE_OK) {
        return make_err(VersioningError::DatabaseError);
    }
    sqlite3_bind_text(q.stmt, 1, canonical_uri.data(), static_cast<int>(canonical_uri.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int64(q.stmt, 2, static_cast<sqlite3_int64>(limit));

    std::vector<SnapshotMeta> out;
    while (sqlite3_step(q.stmt) == SQLITE_ROW) {
        SnapshotMeta m;
        m.snapshot_id = sqlite3_column_int64(q.stmt, 0);
        m.canonical_uri = col_text(q.stmt, 1);
        m.doc_id = core::DocumentId{col_text(q.stmt, 2)};
        m.title = col_text(q.stmt, 3);
        m.origin_kind = static_cast<core::DocumentOriginKind>(sqlite3_column_int(q.stmt, 4));
        m.captured_at_ms = sqlite3_column_int64(q.stmt, 5);
        const auto bytes = sqlite3_column_int64(q.stmt, 6);
        m.byte_length = bytes > 0 ? static_cast<std::size_t>(bytes) : 0;
        out.push_back(std::move(m));
    }
    return out;
}

Result<std::unique_ptr<core::XanaduDocument>, VersioningError> SnapshotStore::load_snapshot(
    std::int64_t snapshot_id,
    std::shared_ptr<core::BufferStore> buffer_store) const {

    if (!impl_ || impl_->db == nullptr || !buffer_store) {
        return make_err(VersioningError::DatabaseError);
    }

    std::lock_guard<std::mutex> lock(impl_->mutex);
    StmtGuard q;
    const char* sql =
        "SELECT canonical_uri, title, origin_kind, content_utf8 "
        "FROM document_snapshots "
        "WHERE snapshot_id = ?1 LIMIT 1;";
    if (sqlite3_prepare_v2(impl_->db, sql, -1, &q.stmt, nullptr) != SQLITE_OK) {
        return make_err(VersioningError::DatabaseError);
    }
    sqlite3_bind_int64(q.stmt, 1, snapshot_id);

    if (sqlite3_step(q.stmt) != SQLITE_ROW) {
        return make_err(VersioningError::NotFound);
    }

    std::string uri = col_text(q.stmt, 0);
    std::string title = col_text(q.stmt, 1);
    const auto origin_kind = static_cast<core::DocumentOriginKind>(sqlite3_column_int(q.stmt, 2));
    std::string content = col_text(q.stmt, 3);

    auto doc_res = core::XanaduDocument::create_immutable_snapshot(
        std::move(uri), std::move(title), origin_kind, std::move(content), std::move(buffer_store));
    if (doc_res.is_err()) {
        return make_err(VersioningError::DatabaseError);
    }
    return std::move(doc_res.value());
}

Result<std::size_t, VersioningError> SnapshotStore::prune_older_than(std::int64_t cutoff_unix_ms) {
    if (!impl_ || impl_->db == nullptr) {
        return make_err(VersioningError::DatabaseError);
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    StmtGuard del;
    const char* sql = "DELETE FROM document_snapshots WHERE captured_at_ms < ?1;";
    if (sqlite3_prepare_v2(impl_->db, sql, -1, &del.stmt, nullptr) != SQLITE_OK) {
        return make_err(VersioningError::DatabaseError);
    }
    sqlite3_bind_int64(del.stmt, 1, cutoff_unix_ms);
    if (sqlite3_step(del.stmt) != SQLITE_DONE) {
        return make_err(VersioningError::DatabaseError);
    }
    const int changes = sqlite3_changes(impl_->db);
    return changes > 0 ? static_cast<std::size_t>(changes) : 0;
}

} // namespace xanadu::versioning
