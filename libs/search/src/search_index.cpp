#include <xanadu/search/search_index.hpp>

#include <xanadu/core/schema_migrator.hpp>
#include <xanadu/foundation/utf8.hpp>

#include <sqlite3.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <limits>
#include <mutex>
#include <utility>

namespace xanadu::search {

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

std::vector<std::string> split_query_terms(std::string_view text) {
    std::vector<std::string> terms;
    std::size_t i = 0;
    while (i < text.size()) {
        while (i < text.size() && std::isspace(static_cast<unsigned char>(text[i]))) {
            ++i;
        }
        if (i >= text.size()) break;
        const std::size_t start = i;
        while (i < text.size() && !std::isspace(static_cast<unsigned char>(text[i]))) {
            ++i;
        }
        if (i > start) {
            terms.emplace_back(text.substr(start, i - start));
        }
    }
    return terms;
}

std::size_t count_utf8_codepoints(std::string_view sv) noexcept {
    std::size_t count = 0;
    std::size_t off = 0;
    while (off < sv.size()) {
        (void)foundation::utf8::decode_next(sv, off);
        ++count;
    }
    return count;
}

std::string ascii_lower(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) {
        const auto uc = static_cast<unsigned char>(c);
        if (uc >= 'A' && uc <= 'Z') {
            out.push_back(static_cast<char>(uc + ('a' - 'A')));
        } else {
            out.push_back(c);
        }
    }
    return out;
}

std::string escape_like_pattern(std::string_view term) {
    std::string out;
    out.reserve(term.size() + 4);
    out.push_back('%');
    for (char c : term) {
        if (c == '%' || c == '_' || c == '\\') {
            out.push_back('\\');
        }
        out.push_back(c);
    }
    out.push_back('%');
    return out;
}

std::string build_fts5_match_expr(const std::vector<std::string>& terms) {
    std::string expr;
    for (std::size_t i = 0; i < terms.size(); ++i) {
        if (i > 0) expr.push_back(' ');
        expr.push_back('"');
        for (char c : terms[i]) {
            if (c == '"') expr.push_back('"');
            expr.push_back(c);
        }
        expr.push_back('"');
    }
    return expr;
}

bool origin_matches_mask(core::DocumentOriginKind kind, std::uint32_t mask) noexcept {
    const auto bit = static_cast<std::uint32_t>(kind);
    if (bit >= 32U) return true;
    return (mask & (1U << bit)) != 0U;
}

// Finds exact UTF-8 codepoint-aligned match offset/length in haystack (ASCII case-insensitive).
bool find_utf8_match(
    std::string_view haystack,
    std::string_view needle,
    std::uint32_t& out_offset,
    std::uint32_t& out_length) {
    if (needle.empty() || haystack.empty()) {
        return false;
    }
    const std::string low_hay = ascii_lower(haystack);
    const std::string low_ndl = ascii_lower(needle);

    std::size_t pos = low_hay.find(low_ndl);
    while (pos != std::string::npos) {
        const std::size_t end = pos + low_ndl.size();
        if (foundation::utf8::is_codepoint_boundary(haystack, pos) &&
            foundation::utf8::is_codepoint_boundary(haystack, end)) {
            out_offset = static_cast<std::uint32_t>(pos);
            out_length = static_cast<std::uint32_t>(low_ndl.size());
            return true;
        }
        pos = low_hay.find(low_ndl, pos + 1);
    }
    return false;
}

std::size_t count_occurrences(std::string_view haystack, std::string_view needle) {
    if (needle.empty() || haystack.empty()) return 0;
    const std::string low_hay = ascii_lower(haystack);
    const std::string low_ndl = ascii_lower(needle);
    std::size_t count = 0;
    std::size_t pos = 0;
    while ((pos = low_hay.find(low_ndl, pos)) != std::string::npos) {
        ++count;
        pos += low_ndl.size();
    }
    return count;
}

void build_snippet(
    std::string_view content,
    std::uint32_t match_off,
    std::uint32_t match_len,
    std::string& out_snippet,
    std::uint32_t& out_match_off,
    std::uint32_t& out_match_len) {
    if (content.empty()) {
        out_snippet.clear();
        out_match_off = 0;
        out_match_len = 0;
        return;
    }

    constexpr std::size_t kContextBytes = 48;
    const std::size_t raw_start = (match_off > kContextBytes) ? (match_off - kContextBytes) : 0;
    const std::size_t raw_end = std::min<std::size_t>(content.size(), static_cast<std::size_t>(match_off) + match_len + kContextBytes);

    const std::size_t start = foundation::utf8::snap_to_codepoint_boundary(
        content, raw_start, foundation::utf8::SnapDirection::Ceil);
    const std::size_t end = foundation::utf8::snap_to_codepoint_boundary(
        content, raw_end, foundation::utf8::SnapDirection::Floor);

    const std::size_t safe_start = std::min(start, static_cast<std::size_t>(match_off));
    const std::size_t safe_end = std::max(end, std::min<std::size_t>(content.size(), static_cast<std::size_t>(match_off) + match_len));

    out_snippet.clear();
    if (safe_start > 0) {
        out_snippet += "...";
    }
    const std::size_t prefix_len = out_snippet.size();
    out_snippet.append(content.substr(safe_start, safe_end - safe_start));
    if (safe_end < content.size()) {
        out_snippet += "...";
    }
    // Replace newlines with spaces for single-line preview readability
    for (char& c : out_snippet) {
        if (c == '\n' || c == '\r' || c == '\t') c = ' ';
    }

    if (match_len > 0 && match_off >= safe_start) {
        out_match_off = static_cast<std::uint32_t>(prefix_len + (match_off - safe_start));
        out_match_len = match_len;
    } else {
        out_match_off = 0;
        out_match_len = 0;
    }
}

} // namespace

struct SearchIndex::Impl {
    mutable std::mutex mutex;
    sqlite3* db{nullptr};
    bool has_fts5{false};

    ~Impl() {
        if (db != nullptr) {
            sqlite3_close(db);
        }
    }
};

SearchIndex::SearchIndex(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
SearchIndex::~SearchIndex() = default;
SearchIndex::SearchIndex(SearchIndex&&) noexcept = default;
SearchIndex& SearchIndex::operator=(SearchIndex&&) noexcept = default;

Result<SearchIndex, core::CoreError> SearchIndex::open(const std::filesystem::path& db_path) {
    auto impl = std::make_unique<Impl>();
    const std::string path_str = db_path.string();
    const int rc = sqlite3_open_v2(
        path_str.c_str(),
        &impl->db,
        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
        nullptr);
    if (rc != SQLITE_OK || impl->db == nullptr) {
        return make_err(core::CoreError::DatabaseError);
    }
    if (auto mig = core::SchemaMigrator::migrate(impl->db); mig.is_err()) {
        return make_err(core::CoreError::DatabaseError);
    }
    impl->has_fts5 = core::SchemaMigrator::has_fts5_support(impl->db);
    return SearchIndex(std::move(impl));
}

bool SearchIndex::fts5_enabled() const noexcept {
    return impl_ && impl_->has_fts5;
}

Result<IndexOutcome, core::CoreError> SearchIndex::index_document(
    const core::XanaduDocument& doc,
    const privacy::DocumentPrivacyContext& privacy_ctx) {
    // Hard privacy invariant: never index ephemeral Tor or .onion documents into SQLite on disk.
    if (!privacy::PersistenceGuard::allow_disk_write(privacy_ctx)) {
        return IndexOutcome::SkippedEphemeralTor;
    }

    const std::string content = doc.text_all();
    constexpr const char* kUpsertSql = R"SQL(
        INSERT INTO search_docs (doc_id, canonical_uri, title, origin_kind, content_utf8, indexed_at_ms)
        VALUES (?, ?, ?, ?, ?, ?)
        ON CONFLICT(doc_id) DO UPDATE SET
            canonical_uri = excluded.canonical_uri,
            title         = excluded.title,
            origin_kind   = excluded.origin_kind,
            content_utf8  = excluded.content_utf8,
            indexed_at_ms = excluded.indexed_at_ms;
    )SQL";

    std::lock_guard lock(impl_->mutex);
    StmtGuard stmt;
    if (sqlite3_prepare_v2(impl_->db, kUpsertSql, -1, &stmt.stmt, nullptr) != SQLITE_OK) {
        return make_err(core::CoreError::DatabaseError);
    }

    const auto& doc_id = doc.id().value;
    const auto& uri = doc.canonical_uri();
    const auto& title = doc.title();

    sqlite3_bind_text(stmt.stmt, 1, doc_id.data(), static_cast<int>(doc_id.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt.stmt, 2, uri.data(), static_cast<int>(uri.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt.stmt, 3, title.data(), static_cast<int>(title.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt.stmt, 4, static_cast<int>(doc.origin_kind()));
    sqlite3_bind_text(stmt.stmt, 5, content.data(), static_cast<int>(content.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt.stmt, 6, now_unix_ms());

    if (sqlite3_step(stmt.stmt) != SQLITE_DONE) {
        return make_err(core::CoreError::DatabaseError);
    }
    return IndexOutcome::Indexed;
}

Result<std::monostate, core::CoreError> SearchIndex::remove_document(const core::DocumentId& doc_id) {
    std::lock_guard lock(impl_->mutex);
    StmtGuard stmt;
    if (sqlite3_prepare_v2(impl_->db, "DELETE FROM search_docs WHERE doc_id = ?;", -1, &stmt.stmt, nullptr) != SQLITE_OK) {
        return make_err(core::CoreError::DatabaseError);
    }
    sqlite3_bind_text(stmt.stmt, 1, doc_id.value.data(), static_cast<int>(doc_id.value.size()), SQLITE_TRANSIENT);
    if (sqlite3_step(stmt.stmt) != SQLITE_DONE) {
        return make_err(core::CoreError::DatabaseError);
    }
    return std::monostate{};
}

Result<std::size_t, core::CoreError> SearchIndex::document_count() const {
    std::lock_guard lock(impl_->mutex);
    StmtGuard stmt;
    if (sqlite3_prepare_v2(impl_->db, "SELECT COUNT(*) FROM search_docs;", -1, &stmt.stmt, nullptr) != SQLITE_OK) {
        return make_err(core::CoreError::DatabaseError);
    }
    if (sqlite3_step(stmt.stmt) == SQLITE_ROW) {
        return static_cast<std::size_t>(sqlite3_column_int64(stmt.stmt, 0));
    }
    return static_cast<std::size_t>(0);
}

Result<std::vector<SearchHit>, core::CoreError> SearchIndex::search(const SearchQuery& query) const {
    std::vector<SearchHit> results;
    const auto terms = split_query_terms(query.text);
    if (terms.empty() || query.limit == 0 || query.origin_kind_mask == 0U) {
        return results;
    }

    std::size_t min_cp = std::numeric_limits<std::size_t>::max();
    for (const auto& t : terms) {
        min_cp = std::min(min_cp, count_utf8_codepoints(t));
    }

    std::lock_guard lock(impl_->mutex);
    const bool use_fts5 = impl_->has_fts5 && (min_cp >= 3);
    const auto origin_mask_i64 = static_cast<sqlite3_int64>(query.origin_kind_mask);

    auto materialize_hit = [&](
        std::string doc_id,
        std::string canonical_uri,
        std::string title,
        core::DocumentOriginKind origin_kind,
        const std::string& content,
        double score,
        bool fallback_used) {
        if (!origin_matches_mask(origin_kind, query.origin_kind_mask)) {
            return;
        }
        std::uint32_t off = 0;
        std::uint32_t len = 0;
        // Prefer full query match if present, otherwise first matching term
        if (!find_utf8_match(content, query.text, off, len)) {
            for (const auto& t : terms) {
                if (find_utf8_match(content, t, off, len)) {
                    break;
                }
            }
        }

        SearchHit hit;
        hit.matched_span = core::SpanRef{core::DocumentId{std::move(doc_id)}, off, len};
        hit.canonical_uri = std::move(canonical_uri);
        hit.title = std::move(title);
        hit.origin_kind = origin_kind;
        hit.score = score;
        hit.used_short_query_fallback = fallback_used;
        build_snippet(content, off, len, hit.snippet_utf8, hit.snippet_match_offset, hit.snippet_match_length);
        results.push_back(std::move(hit));
    };

    if (use_fts5) {
        constexpr const char* kFtsSql = R"SQL(
            SELECT d.doc_id, d.canonical_uri, d.title, d.origin_kind, d.content_utf8,
                   bm25(search_fts, 3.0, 1.0) AS rank_score
            FROM search_fts
            JOIN search_docs d ON d.doc_rowid = search_fts.rowid
            WHERE search_fts MATCH ?
              AND (d.origin_kind < 0 OR d.origin_kind >= 32 OR ((1 << d.origin_kind) & ?) != 0)
            ORDER BY rank_score ASC
            LIMIT ?;
        )SQL";
        StmtGuard stmt;
        if (sqlite3_prepare_v2(impl_->db, kFtsSql, -1, &stmt.stmt, nullptr) != SQLITE_OK) {
            return make_err(core::CoreError::DatabaseError);
        }
        const std::string match_expr = build_fts5_match_expr(terms);
        sqlite3_bind_text(stmt.stmt, 1, match_expr.data(), static_cast<int>(match_expr.size()), SQLITE_TRANSIENT);
        sqlite3_bind_int64(stmt.stmt, 2, origin_mask_i64);
        sqlite3_bind_int64(stmt.stmt, 3, static_cast<sqlite3_int64>(query.limit));

        while (sqlite3_step(stmt.stmt) == SQLITE_ROW) {
            const auto origin = static_cast<core::DocumentOriginKind>(sqlite3_column_int(stmt.stmt, 3));
            const double bm25_val = sqlite3_column_double(stmt.stmt, 5);
            // Lower bm25 is better in SQLite FTS5; invert sign so higher SearchHit::score = better
            materialize_hit(
                col_text(stmt.stmt, 0),
                col_text(stmt.stmt, 1),
                col_text(stmt.stmt, 2),
                origin,
                col_text(stmt.stmt, 4),
                -bm25_val,
                false);
            if (results.size() >= query.limit) break;
        }
        return results;
    }

    // Short-query fallback (< 3 Unicode codepoints, e.g. 1-2 char CJK like "光", "検索", "AI")
    std::string sql =
        "SELECT doc_id, canonical_uri, title, origin_kind, content_utf8 "
        "FROM search_docs WHERE (origin_kind < 0 OR origin_kind >= 32 OR ((1 << origin_kind) & ?) != 0)";
    for (std::size_t i = 0; i < terms.size(); ++i) {
        sql += " AND (title LIKE ? ESCAPE '\\' OR content_utf8 LIKE ? ESCAPE '\\')";
    }
    sql += " LIMIT ?;";

    StmtGuard stmt;
    if (sqlite3_prepare_v2(impl_->db, sql.c_str(), -1, &stmt.stmt, nullptr) != SQLITE_OK) {
        return make_err(core::CoreError::DatabaseError);
    }

    int bind_idx = 1;
    sqlite3_bind_int64(stmt.stmt, bind_idx++, origin_mask_i64);
    std::vector<std::string> patterns;
    patterns.reserve(terms.size());
    for (const auto& t : terms) {
        patterns.push_back(escape_like_pattern(t));
        const auto& pat = patterns.back();
        sqlite3_bind_text(stmt.stmt, bind_idx++, pat.data(), static_cast<int>(pat.size()), SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt.stmt, bind_idx++, pat.data(), static_cast<int>(pat.size()), SQLITE_TRANSIENT);
    }
    sqlite3_bind_int64(stmt.stmt, bind_idx, static_cast<sqlite3_int64>(query.limit * 4));

    while (sqlite3_step(stmt.stmt) == SQLITE_ROW) {
        const auto doc_id = col_text(stmt.stmt, 0);
        const auto uri = col_text(stmt.stmt, 1);
        const auto title = col_text(stmt.stmt, 2);
        const auto origin = static_cast<core::DocumentOriginKind>(sqlite3_column_int(stmt.stmt, 3));
        const auto content = col_text(stmt.stmt, 4);

        double score = 0.0;
        for (const auto& t : terms) {
            score += 3.0 * static_cast<double>(count_occurrences(title, t));
            score += 1.0 * static_cast<double>(count_occurrences(content, t));
        }
        materialize_hit(doc_id, uri, title, origin, content, score, true);
    }

    std::stable_sort(results.begin(), results.end(), [](const SearchHit& a, const SearchHit& b) {
        return a.score > b.score;
    });
    if (results.size() > query.limit) {
        results.resize(query.limit);
    }
    return results;
}

} // namespace xanadu::search
