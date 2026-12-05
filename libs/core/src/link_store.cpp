#include <xanadu/core/link_store.hpp>
#include <xanadu/core/schema_migrator.hpp>

#include <sqlite3.h>

#include <chrono>
#include <unordered_set>

namespace xanadu::core {

namespace {

std::int64_t now_unix_ms() noexcept {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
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
    const unsigned char* raw = sqlite3_column_text(stmt, col);
    const int bytes = sqlite3_column_bytes(stmt, col);
    if (raw == nullptr || bytes <= 0) {
        return {};
    }
    return std::string(reinterpret_cast<const char*>(raw), static_cast<std::size_t>(bytes));
}

LinkRecord row_to_link_record(sqlite3_stmt* stmt) {
    LinkRecord rec;
    rec.link_id = sqlite3_column_int64(stmt, 0);
    rec.source.doc_id = DocumentId{col_text(stmt, 1)};
    rec.source.byte_offset = static_cast<std::uint32_t>(sqlite3_column_int64(stmt, 2));
    rec.source.byte_length = static_cast<std::uint32_t>(sqlite3_column_int64(stmt, 3));
    rec.target.doc_id = DocumentId{col_text(stmt, 4)};
    rec.target.byte_offset = static_cast<std::uint32_t>(sqlite3_column_int64(stmt, 5));
    rec.target.byte_length = static_cast<std::uint32_t>(sqlite3_column_int64(stmt, 6));
    rec.type = static_cast<LinkType>(sqlite3_column_int(stmt, 7));
    rec.created_at_unix_ms = sqlite3_column_int64(stmt, 8);
    return rec;
}

ImageTransclusionRecord row_to_image_transclusion_record(sqlite3_stmt* stmt) {
    ImageTransclusionRecord rec;
    rec.link_id = sqlite3_column_int64(stmt, 0);
    rec.source_doc_id = DocumentId{col_text(stmt, 1)};
    rec.source_offset = static_cast<std::uint32_t>(sqlite3_column_int64(stmt, 2));
    rec.target_image.image_uri = col_text(stmt, 3);
    rec.target_image.origin_doc_id = DocumentId{col_text(stmt, 4)};
    rec.target_image.crop.x = static_cast<float>(sqlite3_column_double(stmt, 5));
    rec.target_image.crop.y = static_cast<float>(sqlite3_column_double(stmt, 6));
    rec.target_image.crop.w = static_cast<float>(sqlite3_column_double(stmt, 7));
    rec.target_image.crop.h = static_cast<float>(sqlite3_column_double(stmt, 8));
    rec.created_at_unix_ms = sqlite3_column_int64(stmt, 9);
    return rec;
}

} // namespace

struct LinkStore::Impl {
    sqlite3* db{nullptr};

    ~Impl() {
        if (db != nullptr) {
            sqlite3_close(db);
        }
    }

    bool exec_sql(const char* sql) const noexcept {
        char* err = nullptr;
        const int rc = sqlite3_exec(db, sql, nullptr, nullptr, &err);
        if (err != nullptr) {
            sqlite3_free(err);
        }
        return rc == SQLITE_OK;
    }
};

LinkStore::LinkStore(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
LinkStore::~LinkStore() = default;
LinkStore::LinkStore(LinkStore&&) noexcept = default;
LinkStore& LinkStore::operator=(LinkStore&&) noexcept = default;

Result<LinkStore, CoreError> LinkStore::open(const std::filesystem::path& db_path) {
    auto impl = std::make_unique<Impl>();
    const std::string path_str = db_path.string();
    const int rc = sqlite3_open_v2(
        path_str.c_str(),
        &impl->db,
        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
        nullptr);
    if (rc != SQLITE_OK || impl->db == nullptr) {
        return make_err(CoreError::DatabaseError);
    }
    if (auto mig = SchemaMigrator::migrate(impl->db); mig.is_err()) {
        return make_err(CoreError::DatabaseError);
    }
    return LinkStore(std::move(impl));
}

Result<std::int64_t, CoreError> LinkStore::put_link(const SpanRef& source, const SpanRef& target, LinkType type) {
    constexpr const char* kInsertSql =
        "INSERT INTO links (source_doc_id, source_offset, source_length, "
        "target_doc_id, target_offset, target_length, link_type, created_at_unix_ms) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?);";

    StmtGuard guard;
    if (sqlite3_prepare_v2(impl_->db, kInsertSql, -1, &guard.stmt, nullptr) != SQLITE_OK) {
        return make_err(CoreError::DatabaseError);
    }

    sqlite3_bind_text(guard.stmt, 1, source.doc_id.value.data(), static_cast<int>(source.doc_id.value.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int64(guard.stmt, 2, source.byte_offset);
    sqlite3_bind_int64(guard.stmt, 3, source.byte_length);
    sqlite3_bind_text(guard.stmt, 4, target.doc_id.value.data(), static_cast<int>(target.doc_id.value.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int64(guard.stmt, 5, target.byte_offset);
    sqlite3_bind_int64(guard.stmt, 6, target.byte_length);
    sqlite3_bind_int(guard.stmt, 7, static_cast<int>(type));
    sqlite3_bind_int64(guard.stmt, 8, now_unix_ms());

    if (sqlite3_step(guard.stmt) != SQLITE_DONE) {
        return make_err(CoreError::DatabaseError);
    }
    return static_cast<std::int64_t>(sqlite3_last_insert_rowid(impl_->db));
}

Result<std::monostate, CoreError> LinkStore::replace_document_outbound_links(
    const DocumentId& source_doc,
    std::span<const std::pair<SpanRef, std::pair<SpanRef, LinkType>>> links) {

    if (!impl_->exec_sql("BEGIN IMMEDIATE;")) {
        return make_err(CoreError::DatabaseError);
    }

    {
        StmtGuard del;
        if (sqlite3_prepare_v2(impl_->db, "DELETE FROM links WHERE source_doc_id = ?;", -1, &del.stmt, nullptr) != SQLITE_OK) {
            impl_->exec_sql("ROLLBACK;");
            return make_err(CoreError::DatabaseError);
        }
        sqlite3_bind_text(del.stmt, 1, source_doc.value.data(), static_cast<int>(source_doc.value.size()), SQLITE_TRANSIENT);
        if (sqlite3_step(del.stmt) != SQLITE_DONE) {
            impl_->exec_sql("ROLLBACK;");
            return make_err(CoreError::DatabaseError);
        }
    }

    constexpr const char* kInsertSql =
        "INSERT INTO links (source_doc_id, source_offset, source_length, "
        "target_doc_id, target_offset, target_length, link_type, created_at_unix_ms) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?);";
    StmtGuard ins;
    if (sqlite3_prepare_v2(impl_->db, kInsertSql, -1, &ins.stmt, nullptr) != SQLITE_OK) {
        impl_->exec_sql("ROLLBACK;");
        return make_err(CoreError::DatabaseError);
    }

    const std::int64_t ts = now_unix_ms();
    for (const auto& [src, dst_and_type] : links) {
        const auto& [dst, type] = dst_and_type;
        sqlite3_reset(ins.stmt);
        sqlite3_clear_bindings(ins.stmt);
        sqlite3_bind_text(ins.stmt, 1, src.doc_id.value.data(), static_cast<int>(src.doc_id.value.size()), SQLITE_TRANSIENT);
        sqlite3_bind_int64(ins.stmt, 2, src.byte_offset);
        sqlite3_bind_int64(ins.stmt, 3, src.byte_length);
        sqlite3_bind_text(ins.stmt, 4, dst.doc_id.value.data(), static_cast<int>(dst.doc_id.value.size()), SQLITE_TRANSIENT);
        sqlite3_bind_int64(ins.stmt, 5, dst.byte_offset);
        sqlite3_bind_int64(ins.stmt, 6, dst.byte_length);
        sqlite3_bind_int(ins.stmt, 7, static_cast<int>(type));
        sqlite3_bind_int64(ins.stmt, 8, ts);
        if (sqlite3_step(ins.stmt) != SQLITE_DONE) {
            impl_->exec_sql("ROLLBACK;");
            return make_err(CoreError::DatabaseError);
        }
    }

    if (!impl_->exec_sql("COMMIT;")) {
        impl_->exec_sql("ROLLBACK;");
        return make_err(CoreError::DatabaseError);
    }
    return std::monostate{};
}

Result<std::vector<LinkRecord>, CoreError> LinkStore::get_forward_links(const DocumentId& source_doc) const {
    constexpr const char* kSql =
        "SELECT link_id, source_doc_id, source_offset, source_length, "
        "target_doc_id, target_offset, target_length, link_type, created_at_unix_ms "
        "FROM links WHERE source_doc_id = ? ORDER BY source_offset, link_id;";

    StmtGuard guard;
    if (sqlite3_prepare_v2(impl_->db, kSql, -1, &guard.stmt, nullptr) != SQLITE_OK) {
        return make_err(CoreError::DatabaseError);
    }
    sqlite3_bind_text(guard.stmt, 1, source_doc.value.data(), static_cast<int>(source_doc.value.size()), SQLITE_TRANSIENT);

    std::vector<LinkRecord> out;
    int rc = SQLITE_OK;
    while ((rc = sqlite3_step(guard.stmt)) == SQLITE_ROW) {
        out.push_back(row_to_link_record(guard.stmt));
    }
    if (rc != SQLITE_DONE) {
        return make_err(CoreError::DatabaseError);
    }
    return out;
}

Result<std::vector<LinkRecord>, CoreError> LinkStore::get_backlinks(const DocumentId& target_doc) const {
    constexpr const char* kSql =
        "SELECT link_id, source_doc_id, source_offset, source_length, "
        "target_doc_id, target_offset, target_length, link_type, created_at_unix_ms "
        "FROM links WHERE target_doc_id = ? ORDER BY target_offset, link_id;";

    StmtGuard guard;
    if (sqlite3_prepare_v2(impl_->db, kSql, -1, &guard.stmt, nullptr) != SQLITE_OK) {
        return make_err(CoreError::DatabaseError);
    }
    sqlite3_bind_text(guard.stmt, 1, target_doc.value.data(), static_cast<int>(target_doc.value.size()), SQLITE_TRANSIENT);

    std::vector<LinkRecord> out;
    int rc = SQLITE_OK;
    while ((rc = sqlite3_step(guard.stmt)) == SQLITE_ROW) {
        out.push_back(row_to_link_record(guard.stmt));
    }
    if (rc != SQLITE_DONE) {
        return make_err(CoreError::DatabaseError);
    }
    return out;
}

Result<std::vector<LinkRecord>, CoreError> LinkStore::get_backlinks_overlapping(const SpanRef& target_span) const {
    // Overlap condition: row.target_offset < query.end && (row.target_offset + row.target_length) > query.start
    constexpr const char* kSql =
        "SELECT link_id, source_doc_id, source_offset, source_length, "
        "target_doc_id, target_offset, target_length, link_type, created_at_unix_ms "
        "FROM links WHERE target_doc_id = ? AND target_offset < ? AND (target_offset + target_length) > ? "
        "ORDER BY target_offset, link_id;";

    StmtGuard guard;
    if (sqlite3_prepare_v2(impl_->db, kSql, -1, &guard.stmt, nullptr) != SQLITE_OK) {
        return make_err(CoreError::DatabaseError);
    }
    sqlite3_bind_text(guard.stmt, 1, target_span.doc_id.value.data(), static_cast<int>(target_span.doc_id.value.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int64(guard.stmt, 2, target_span.end_offset());
    sqlite3_bind_int64(guard.stmt, 3, target_span.byte_offset);

    std::vector<LinkRecord> out;
    int rc = SQLITE_OK;
    while ((rc = sqlite3_step(guard.stmt)) == SQLITE_ROW) {
        out.push_back(row_to_link_record(guard.stmt));
    }
    if (rc != SQLITE_DONE) {
        return make_err(CoreError::DatabaseError);
    }
    return out;
}

Result<std::vector<LinkRecord>, CoreError> LinkStore::list_all_links(std::size_t limit) const {
    if (!impl_ || impl_->db == nullptr) {
        return make_err(CoreError::DatabaseError);
    }
    constexpr const char* kSql =
        "SELECT link_id, source_doc_id, source_offset, source_length, "
        "target_doc_id, target_offset, target_length, link_type, created_at_unix_ms "
        "FROM links ORDER BY created_at_unix_ms DESC, link_id DESC LIMIT ?;";

    StmtGuard guard;
    if (sqlite3_prepare_v2(impl_->db, kSql, -1, &guard.stmt, nullptr) != SQLITE_OK) {
        return make_err(CoreError::DatabaseError);
    }
    sqlite3_bind_int64(guard.stmt, 1, static_cast<sqlite3_int64>(limit));

    std::vector<LinkRecord> out;
    int rc = SQLITE_OK;
    while ((rc = sqlite3_step(guard.stmt)) == SQLITE_ROW) {
        out.push_back(row_to_link_record(guard.stmt));
    }
    if (rc != SQLITE_DONE) {
        return make_err(CoreError::DatabaseError);
    }
    return out;
}

Result<std::monostate, CoreError> LinkStore::save_xanadu_document(const XanaduDocument& doc) {
    if (!impl_->exec_sql("BEGIN IMMEDIATE;")) {
        return make_err(CoreError::DatabaseError);
    }

    auto rollback_err = [this]() -> Result<std::monostate, CoreError> {
        impl_->exec_sql("ROLLBACK;");
        return make_err(CoreError::DatabaseError);
    };

    const auto& pt = doc.piece_table();
    const auto store = pt.buffer_store();

    // 1. Persist any referenced immutable origin buffers so transclusions survive browser restarts
    if (store) {
        StmtGuard buf_ins;
        if (sqlite3_prepare_v2(impl_->db,
                "INSERT OR IGNORE INTO origin_buffers (doc_id, utf8_content) VALUES (?, ?);",
                -1, &buf_ins.stmt, nullptr) != SQLITE_OK) {
            return rollback_err();
        }
        std::unordered_set<std::string> saved_origins;
        for (const auto& piece : pt.pieces()) {
            if (piece.source == BufferSource::LocalAppend) {
                continue;
            }
            if (!saved_origins.insert(piece.origin_doc_id.value).second) {
                continue;
            }
            auto buf = store->find(piece.origin_doc_id);
            if (!buf) {
                continue;
            }
            sqlite3_reset(buf_ins.stmt);
            sqlite3_clear_bindings(buf_ins.stmt);
            sqlite3_bind_text(buf_ins.stmt, 1, piece.origin_doc_id.value.data(),
                              static_cast<int>(piece.origin_doc_id.value.size()), SQLITE_TRANSIENT);
            sqlite3_bind_blob(buf_ins.stmt, 2, buf->data(), static_cast<int>(buf->size()), SQLITE_TRANSIENT);
            if (sqlite3_step(buf_ins.stmt) != SQLITE_DONE) {
                return rollback_err();
            }
        }
    }

    // 2. Upsert document header + append buffer
    {
        StmtGuard doc_ins;
        if (sqlite3_prepare_v2(impl_->db,
                "INSERT OR REPLACE INTO local_documents (canonical_uri, title, append_buffer, updated_at_ms) "
                "VALUES (?, ?, ?, ?);",
                -1, &doc_ins.stmt, nullptr) != SQLITE_OK) {
            return rollback_err();
        }
        const auto append_sv = pt.local_append_buffer();
        sqlite3_bind_text(doc_ins.stmt, 1, doc.canonical_uri().data(), static_cast<int>(doc.canonical_uri().size()), SQLITE_TRANSIENT);
        sqlite3_bind_text(doc_ins.stmt, 2, doc.title().data(), static_cast<int>(doc.title().size()), SQLITE_TRANSIENT);
        sqlite3_bind_blob(doc_ins.stmt, 3, append_sv.data(), static_cast<int>(append_sv.size()), SQLITE_TRANSIENT);
        sqlite3_bind_int64(doc_ins.stmt, 4, now_unix_ms());
        if (sqlite3_step(doc_ins.stmt) != SQLITE_DONE) {
            return rollback_err();
        }
    }

    // 3. Replace piece list
    {
        StmtGuard del_p;
        if (sqlite3_prepare_v2(impl_->db, "DELETE FROM local_pieces WHERE canonical_uri = ?;", -1, &del_p.stmt, nullptr) != SQLITE_OK) {
            return rollback_err();
        }
        sqlite3_bind_text(del_p.stmt, 1, doc.canonical_uri().data(), static_cast<int>(doc.canonical_uri().size()), SQLITE_TRANSIENT);
        if (sqlite3_step(del_p.stmt) != SQLITE_DONE) {
            return rollback_err();
        }

        StmtGuard ins_p;
        if (sqlite3_prepare_v2(impl_->db,
                "INSERT INTO local_pieces (canonical_uri, seq, source_kind, origin_doc_id, byte_offset, byte_length) "
                "VALUES (?, ?, ?, ?, ?, ?);",
                -1, &ins_p.stmt, nullptr) != SQLITE_OK) {
            return rollback_err();
        }
        int seq = 0;
        for (const auto& p : pt.pieces()) {
            sqlite3_reset(ins_p.stmt);
            sqlite3_clear_bindings(ins_p.stmt);
            sqlite3_bind_text(ins_p.stmt, 1, doc.canonical_uri().data(), static_cast<int>(doc.canonical_uri().size()), SQLITE_TRANSIENT);
            sqlite3_bind_int(ins_p.stmt, 2, seq++);
            sqlite3_bind_int(ins_p.stmt, 3, static_cast<int>(p.source));
            sqlite3_bind_text(ins_p.stmt, 4, p.origin_doc_id.value.data(), static_cast<int>(p.origin_doc_id.value.size()), SQLITE_TRANSIENT);
            sqlite3_bind_int64(ins_p.stmt, 5, p.byte_offset);
            sqlite3_bind_int64(ins_p.stmt, 6, p.byte_length);
            if (sqlite3_step(ins_p.stmt) != SQLITE_DONE) {
                return rollback_err();
            }
        }
    }

    // 4. Replace annotations
    {
        StmtGuard del_a;
        if (sqlite3_prepare_v2(impl_->db, "DELETE FROM local_annotations WHERE canonical_uri = ?;", -1, &del_a.stmt, nullptr) != SQLITE_OK) {
            return rollback_err();
        }
        sqlite3_bind_text(del_a.stmt, 1, doc.canonical_uri().data(), static_cast<int>(doc.canonical_uri().size()), SQLITE_TRANSIENT);
        if (sqlite3_step(del_a.stmt) != SQLITE_DONE) {
            return rollback_err();
        }

        StmtGuard ins_a;
        if (sqlite3_prepare_v2(impl_->db,
                "INSERT INTO local_annotations (canonical_uri, seq, start_byte, end_byte, kind, layer, "
                "level_or_depth, tag_name, dom_id, href, marker_or_note) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?);",
                -1, &ins_a.stmt, nullptr) != SQLITE_OK) {
            return rollback_err();
        }
        int seq = 0;
        for (const auto* ann : doc.annotations().all_live()) {
            sqlite3_reset(ins_a.stmt);
            sqlite3_clear_bindings(ins_a.stmt);
            sqlite3_bind_text(ins_a.stmt, 1, doc.canonical_uri().data(), static_cast<int>(doc.canonical_uri().size()), SQLITE_TRANSIENT);
            sqlite3_bind_int(ins_a.stmt, 2, seq++);
            sqlite3_bind_int64(ins_a.stmt, 3, ann->range.start_byte);
            sqlite3_bind_int64(ins_a.stmt, 4, ann->range.end_byte);
            sqlite3_bind_int(ins_a.stmt, 5, static_cast<int>(ann->kind));
            sqlite3_bind_int(ins_a.stmt, 6, static_cast<int>(ann->layer));
            sqlite3_bind_int(ins_a.stmt, 7, ann->level_or_depth);
            sqlite3_bind_text(ins_a.stmt, 8, ann->tag_name.data(), static_cast<int>(ann->tag_name.size()), SQLITE_TRANSIENT);
            sqlite3_bind_text(ins_a.stmt, 9, ann->dom_id.data(), static_cast<int>(ann->dom_id.size()), SQLITE_TRANSIENT);
            sqlite3_bind_text(ins_a.stmt, 10, ann->href.data(), static_cast<int>(ann->href.size()), SQLITE_TRANSIENT);
            sqlite3_bind_text(ins_a.stmt, 11, ann->marker_or_note.data(), static_cast<int>(ann->marker_or_note.size()), SQLITE_TRANSIENT);
            if (sqlite3_step(ins_a.stmt) != SQLITE_DONE) {
                return rollback_err();
            }
        }
    }

    // 5. Sync transclusion outbound links for this xanadu:// document
    {
        StmtGuard del_l;
        if (sqlite3_prepare_v2(impl_->db,
                "DELETE FROM links WHERE source_doc_id = ? AND link_type = ?;", -1, &del_l.stmt, nullptr) != SQLITE_OK) {
            return rollback_err();
        }
        sqlite3_bind_text(del_l.stmt, 1, doc.id().value.data(), static_cast<int>(doc.id().value.size()), SQLITE_TRANSIENT);
        sqlite3_bind_int(del_l.stmt, 2, static_cast<int>(LinkType::Transclusion));
        if (sqlite3_step(del_l.stmt) != SQLITE_DONE) {
            return rollback_err();
        }

        StmtGuard ins_l;
        if (sqlite3_prepare_v2(impl_->db,
                "INSERT INTO links (source_doc_id, source_offset, source_length, "
                "target_doc_id, target_offset, target_length, link_type, created_at_unix_ms) "
                "VALUES (?, ?, ?, ?, ?, ?, ?, ?);",
                -1, &ins_l.stmt, nullptr) != SQLITE_OK) {
            return rollback_err();
        }
        const std::int64_t ts = now_unix_ms();
        std::uint32_t cursor = 0;
        for (const auto& p : pt.pieces()) {
            if (p.source == BufferSource::ExternalTransclusion) {
                sqlite3_reset(ins_l.stmt);
                sqlite3_clear_bindings(ins_l.stmt);
                sqlite3_bind_text(ins_l.stmt, 1, doc.id().value.data(), static_cast<int>(doc.id().value.size()), SQLITE_TRANSIENT);
                sqlite3_bind_int64(ins_l.stmt, 2, cursor);
                sqlite3_bind_int64(ins_l.stmt, 3, p.byte_length);
                sqlite3_bind_text(ins_l.stmt, 4, p.origin_doc_id.value.data(), static_cast<int>(p.origin_doc_id.value.size()), SQLITE_TRANSIENT);
                sqlite3_bind_int64(ins_l.stmt, 5, p.byte_offset);
                sqlite3_bind_int64(ins_l.stmt, 6, p.byte_length);
                sqlite3_bind_int(ins_l.stmt, 7, static_cast<int>(LinkType::Transclusion));
                sqlite3_bind_int64(ins_l.stmt, 8, ts);
                if (sqlite3_step(ins_l.stmt) != SQLITE_DONE) {
                    return rollback_err();
                }
            }
            cursor += p.byte_length;
        }
    }

    if (!impl_->exec_sql("COMMIT;")) {
        return rollback_err();
    }
    return std::monostate{};
}

Result<std::unique_ptr<XanaduDocument>, CoreError> LinkStore::load_xanadu_document(
    std::string_view canonical_xanadu_uri,
    std::shared_ptr<BufferStore> buffer_store) const {

    if (!buffer_store) {
        return make_err(CoreError::UnknownSourceBuffer);
    }

    std::string title;
    std::string append_buffer;
    {
        StmtGuard q;
        if (sqlite3_prepare_v2(impl_->db,
                "SELECT title, append_buffer FROM local_documents WHERE canonical_uri = ?;",
                -1, &q.stmt, nullptr) != SQLITE_OK) {
            return make_err(CoreError::DatabaseError);
        }
        sqlite3_bind_text(q.stmt, 1, canonical_xanadu_uri.data(), static_cast<int>(canonical_xanadu_uri.size()), SQLITE_TRANSIENT);
        const int rc = sqlite3_step(q.stmt);
        if (rc == SQLITE_DONE) {
            return make_err(CoreError::NotFound);
        }
        if (rc != SQLITE_ROW) {
            return make_err(CoreError::DatabaseError);
        }
        title = col_text(q.stmt, 0);
        const void* blob = sqlite3_column_blob(q.stmt, 1);
        const int blob_len = sqlite3_column_bytes(q.stmt, 1);
        if (blob != nullptr && blob_len > 0) {
            append_buffer.assign(static_cast<const char*>(blob), static_cast<std::size_t>(blob_len));
        }
    }

    std::vector<Piece> pieces;
    {
        StmtGuard qp;
        if (sqlite3_prepare_v2(impl_->db,
                "SELECT source_kind, origin_doc_id, byte_offset, byte_length "
                "FROM local_pieces WHERE canonical_uri = ? ORDER BY seq;",
                -1, &qp.stmt, nullptr) != SQLITE_OK) {
            return make_err(CoreError::DatabaseError);
        }
        sqlite3_bind_text(qp.stmt, 1, canonical_xanadu_uri.data(), static_cast<int>(canonical_xanadu_uri.size()), SQLITE_TRANSIENT);

        int rc = SQLITE_OK;
        while ((rc = sqlite3_step(qp.stmt)) == SQLITE_ROW) {
            Piece p;
            p.source = static_cast<BufferSource>(sqlite3_column_int(qp.stmt, 0));
            p.origin_doc_id = DocumentId{col_text(qp.stmt, 1)};
            p.byte_offset = static_cast<std::uint32_t>(sqlite3_column_int64(qp.stmt, 2));
            p.byte_length = static_cast<std::uint32_t>(sqlite3_column_int64(qp.stmt, 3));
            pieces.push_back(std::move(p));
        }
        if (rc != SQLITE_DONE) {
            return make_err(CoreError::DatabaseError);
        }
    }

    // Hydrate any missing origin_buffers into BufferStore
    {
        StmtGuard qb;
        if (sqlite3_prepare_v2(impl_->db,
                "SELECT utf8_content FROM origin_buffers WHERE doc_id = ?;",
                -1, &qb.stmt, nullptr) != SQLITE_OK) {
            return make_err(CoreError::DatabaseError);
        }
        for (const auto& p : pieces) {
            if (p.source == BufferSource::LocalAppend || buffer_store->contains(p.origin_doc_id)) {
                continue;
            }
            sqlite3_reset(qb.stmt);
            sqlite3_clear_bindings(qb.stmt);
            sqlite3_bind_text(qb.stmt, 1, p.origin_doc_id.value.data(),
                              static_cast<int>(p.origin_doc_id.value.size()), SQLITE_TRANSIENT);
            if (sqlite3_step(qb.stmt) == SQLITE_ROW) {
                const void* blob = sqlite3_column_blob(qb.stmt, 0);
                const int blob_len = sqlite3_column_bytes(qb.stmt, 0);
                std::string content;
                if (blob != nullptr && blob_len > 0) {
                    content.assign(static_cast<const char*>(blob), static_cast<std::size_t>(blob_len));
                }
                auto reg = buffer_store->register_immutable(p.origin_doc_id, std::move(content));
                if (reg.is_err()) {
                    return make_err(reg.error());
                }
            }
        }
    }

    auto doc = XanaduDocument::create_mutable_note(std::string(canonical_xanadu_uri), std::move(title), buffer_store);
    auto restored = doc->piece_table_mut_unsafe().restore_raw(std::move(pieces), std::move(append_buffer));
    if (restored.is_err()) {
        return make_err(restored.error());
    }

    {
        StmtGuard qa;
        if (sqlite3_prepare_v2(impl_->db,
                "SELECT start_byte, end_byte, kind, layer, level_or_depth, tag_name, dom_id, href, marker_or_note "
                "FROM local_annotations WHERE canonical_uri = ? ORDER BY seq;",
                -1, &qa.stmt, nullptr) != SQLITE_OK) {
            return make_err(CoreError::DatabaseError);
        }
        sqlite3_bind_text(qa.stmt, 1, canonical_xanadu_uri.data(), static_cast<int>(canonical_xanadu_uri.size()), SQLITE_TRANSIENT);
        int rc = SQLITE_OK;
        while ((rc = sqlite3_step(qa.stmt)) == SQLITE_ROW) {
            StandoffAnnotation ann;
            ann.range.start_byte = static_cast<std::uint32_t>(sqlite3_column_int64(qa.stmt, 0));
            ann.range.end_byte = static_cast<std::uint32_t>(sqlite3_column_int64(qa.stmt, 1));
            ann.kind = static_cast<AnnotationKind>(sqlite3_column_int(qa.stmt, 2));
            ann.layer = static_cast<AnnotationLayer>(sqlite3_column_int(qa.stmt, 3));
            ann.level_or_depth = static_cast<std::uint8_t>(sqlite3_column_int(qa.stmt, 4));
            ann.tag_name = col_text(qa.stmt, 5);
            ann.dom_id = col_text(qa.stmt, 6);
            ann.href = col_text(qa.stmt, 7);
            ann.marker_or_note = col_text(qa.stmt, 8);
            auto added = doc->add_annotation(std::move(ann));
            if (added.is_err()) {
                return make_err(added.error());
            }
        }
        if (rc != SQLITE_DONE) {
            return make_err(CoreError::DatabaseError);
        }
    }

    return doc;
}

Result<std::vector<std::string>, CoreError> LinkStore::list_xanadu_documents() const {
    StmtGuard q;
    if (sqlite3_prepare_v2(impl_->db,
            "SELECT canonical_uri FROM local_documents ORDER BY updated_at_ms DESC;",
            -1, &q.stmt, nullptr) != SQLITE_OK) {
        return make_err(CoreError::DatabaseError);
    }
    std::vector<std::string> uris;
    int rc = SQLITE_OK;
    while ((rc = sqlite3_step(q.stmt)) == SQLITE_ROW) {
        uris.push_back(col_text(q.stmt, 0));
    }
    if (rc != SQLITE_DONE) {
        return make_err(CoreError::DatabaseError);
    }
    return uris;
}

Result<std::int64_t, CoreError> LinkStore::put_image_transclusion(
    const DocumentId& source_doc,
    std::uint32_t source_offset,
    const ImageSpanRef& target_image) {
    constexpr const char* kInsertSql =
        "INSERT INTO image_transclusions "
        "(source_doc_id, source_offset, image_uri, origin_doc_id, crop_x, crop_y, crop_w, crop_h, created_at_ms) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?);";
    StmtGuard guard;
    if (sqlite3_prepare_v2(impl_->db, kInsertSql, -1, &guard.stmt, nullptr) != SQLITE_OK) {
        return make_err(CoreError::DatabaseError);
    }
    sqlite3_bind_text(guard.stmt, 1, source_doc.value.data(), static_cast<int>(source_doc.value.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int64(guard.stmt, 2, source_offset);
    sqlite3_bind_text(guard.stmt, 3, target_image.image_uri.data(), static_cast<int>(target_image.image_uri.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(guard.stmt, 4, target_image.origin_doc_id.value.data(), static_cast<int>(target_image.origin_doc_id.value.size()), SQLITE_TRANSIENT);
    sqlite3_bind_double(guard.stmt, 5, target_image.crop.x);
    sqlite3_bind_double(guard.stmt, 6, target_image.crop.y);
    sqlite3_bind_double(guard.stmt, 7, target_image.crop.w);
    sqlite3_bind_double(guard.stmt, 8, target_image.crop.h);
    sqlite3_bind_int64(guard.stmt, 9, now_unix_ms());

    if (sqlite3_step(guard.stmt) != SQLITE_DONE) {
        return make_err(CoreError::DatabaseError);
    }
    return sqlite3_last_insert_rowid(impl_->db);
}

Result<std::vector<ImageTransclusionRecord>, CoreError> LinkStore::get_image_transclusions_from(
    const DocumentId& source_doc) const {
    constexpr const char* kSelectSql =
        "SELECT link_id, source_doc_id, source_offset, image_uri, origin_doc_id, crop_x, crop_y, crop_w, crop_h, created_at_ms "
        "FROM image_transclusions WHERE source_doc_id = ? ORDER BY source_offset ASC;";
    StmtGuard q;
    if (sqlite3_prepare_v2(impl_->db, kSelectSql, -1, &q.stmt, nullptr) != SQLITE_OK) {
        return make_err(CoreError::DatabaseError);
    }
    sqlite3_bind_text(q.stmt, 1, source_doc.value.data(), static_cast<int>(source_doc.value.size()), SQLITE_TRANSIENT);

    std::vector<ImageTransclusionRecord> out;
    int rc = SQLITE_OK;
    while ((rc = sqlite3_step(q.stmt)) == SQLITE_ROW) {
        out.push_back(row_to_image_transclusion_record(q.stmt));
    }
    if (rc != SQLITE_DONE) {
        return make_err(CoreError::DatabaseError);
    }
    return out;
}

Result<std::vector<ImageTransclusionRecord>, CoreError> LinkStore::get_image_backlinks(
    const DocumentId& origin_doc) const {
    constexpr const char* kSelectSql =
        "SELECT link_id, source_doc_id, source_offset, image_uri, origin_doc_id, crop_x, crop_y, crop_w, crop_h, created_at_ms "
        "FROM image_transclusions WHERE origin_doc_id = ? ORDER BY created_at_ms DESC;";
    StmtGuard q;
    if (sqlite3_prepare_v2(impl_->db, kSelectSql, -1, &q.stmt, nullptr) != SQLITE_OK) {
        return make_err(CoreError::DatabaseError);
    }
    sqlite3_bind_text(q.stmt, 1, origin_doc.value.data(), static_cast<int>(origin_doc.value.size()), SQLITE_TRANSIENT);

    std::vector<ImageTransclusionRecord> out;
    int rc = SQLITE_OK;
    while ((rc = sqlite3_step(q.stmt)) == SQLITE_ROW) {
        out.push_back(row_to_image_transclusion_record(q.stmt));
    }
    if (rc != SQLITE_DONE) {
        return make_err(CoreError::DatabaseError);
    }
    return out;
}

Result<std::vector<ImageTransclusionRecord>, CoreError> LinkStore::list_all_image_transclusions(
    std::size_t limit) const {
    if (!impl_ || impl_->db == nullptr) {
        return make_err(CoreError::DatabaseError);
    }
    constexpr const char* kSelectSql =
        "SELECT link_id, source_doc_id, source_offset, image_uri, origin_doc_id, crop_x, crop_y, crop_w, crop_h, created_at_ms "
        "FROM image_transclusions ORDER BY created_at_ms DESC, link_id DESC LIMIT ?;";
    StmtGuard q;
    if (sqlite3_prepare_v2(impl_->db, kSelectSql, -1, &q.stmt, nullptr) != SQLITE_OK) {
        return make_err(CoreError::DatabaseError);
    }
    sqlite3_bind_int64(q.stmt, 1, static_cast<sqlite3_int64>(limit));

    std::vector<ImageTransclusionRecord> out;
    int rc = SQLITE_OK;
    while ((rc = sqlite3_step(q.stmt)) == SQLITE_ROW) {
        out.push_back(row_to_image_transclusion_record(q.stmt));
    }
    if (rc != SQLITE_DONE) {
        return make_err(CoreError::DatabaseError);
    }
    return out;
}

} // namespace xanadu::core
