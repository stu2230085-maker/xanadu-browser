#include <xanadu/net/tofu_store.hpp>

#include <xanadu/core/schema_migrator.hpp>

#include <sqlite3.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <mutex>
#include <unordered_map>

namespace xanadu::net {

namespace {

std::int64_t now_unix_ms() noexcept {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

std::string to_lower_ascii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

std::string make_ram_key(std::string_view host, std::uint16_t port) {
    return to_lower_ascii(host) + ":" + std::to_string(port);
}

struct StmtGuard {
    sqlite3_stmt* stmt{nullptr};
    ~StmtGuard() {
        if (stmt != nullptr) sqlite3_finalize(stmt);
    }
};

std::string col_text(sqlite3_stmt* stmt, int col) {
    const unsigned char* raw = sqlite3_column_text(stmt, col);
    const int bytes = sqlite3_column_bytes(stmt, col);
    if (raw == nullptr || bytes <= 0) return {};
    return std::string(reinterpret_cast<const char*>(raw), static_cast<std::size_t>(bytes));
}

} // namespace

struct TofuCertStore::Impl {
    mutable std::mutex mutex;
    sqlite3* db{nullptr};
    std::unordered_map<std::string, TofuRecord> ram_pins;

    ~Impl() {
        if (db != nullptr) {
            sqlite3_close(db);
        }
    }

    std::optional<TofuRecord> load_disk_pin(const std::string& low_host, std::uint16_t port) const {
        if (db == nullptr) return std::nullopt;
        constexpr const char* kSelectSql =
            "SELECT host, port, fingerprint_sha256, subject, first_seen_ms, last_seen_ms, expires_at "
            "FROM tofu_certs WHERE host = ? AND port = ?;";
        StmtGuard stmt;
        if (sqlite3_prepare_v2(db, kSelectSql, -1, &stmt.stmt, nullptr) != SQLITE_OK) {
            return std::nullopt;
        }
        sqlite3_bind_text(stmt.stmt, 1, low_host.data(), static_cast<int>(low_host.size()), SQLITE_TRANSIENT);
        sqlite3_bind_int(stmt.stmt, 2, static_cast<int>(port));
        if (sqlite3_step(stmt.stmt) != SQLITE_ROW) {
            return std::nullopt;
        }
        TofuRecord rec;
        rec.host = col_text(stmt.stmt, 0);
        rec.port = static_cast<std::uint16_t>(sqlite3_column_int(stmt.stmt, 1));
        rec.fingerprint_sha256 = col_text(stmt.stmt, 2);
        rec.subject = col_text(stmt.stmt, 3);
        rec.first_seen_ms = sqlite3_column_int64(stmt.stmt, 4);
        rec.last_seen_ms = sqlite3_column_int64(stmt.stmt, 5);
        rec.expires_at = col_text(stmt.stmt, 6);
        rec.ephemeral_ram_only = false;
        return rec;
    }

    bool upsert_disk_pin(const TofuRecord& rec) const {
        if (db == nullptr) return false;
        constexpr const char* kUpsertSql = R"SQL(
            INSERT INTO tofu_certs (host, port, fingerprint_sha256, subject, first_seen_ms, last_seen_ms, expires_at)
            VALUES (?, ?, ?, ?, ?, ?, ?)
            ON CONFLICT(host, port) DO UPDATE SET
                fingerprint_sha256 = excluded.fingerprint_sha256,
                subject            = excluded.subject,
                last_seen_ms       = excluded.last_seen_ms,
                expires_at         = excluded.expires_at;
        )SQL";
        StmtGuard stmt;
        if (sqlite3_prepare_v2(db, kUpsertSql, -1, &stmt.stmt, nullptr) != SQLITE_OK) {
            return false;
        }
        sqlite3_bind_text(stmt.stmt, 1, rec.host.data(), static_cast<int>(rec.host.size()), SQLITE_TRANSIENT);
        sqlite3_bind_int(stmt.stmt, 2, static_cast<int>(rec.port));
        sqlite3_bind_text(stmt.stmt, 3, rec.fingerprint_sha256.data(), static_cast<int>(rec.fingerprint_sha256.size()), SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt.stmt, 4, rec.subject.data(), static_cast<int>(rec.subject.size()), SQLITE_TRANSIENT);
        sqlite3_bind_int64(stmt.stmt, 5, rec.first_seen_ms);
        sqlite3_bind_int64(stmt.stmt, 6, rec.last_seen_ms);
        sqlite3_bind_text(stmt.stmt, 7, rec.expires_at.data(), static_cast<int>(rec.expires_at.size()), SQLITE_TRANSIENT);
        return sqlite3_step(stmt.stmt) == SQLITE_DONE;
    }
};

TofuCertStore::TofuCertStore(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
TofuCertStore::~TofuCertStore() = default;
TofuCertStore::TofuCertStore(TofuCertStore&&) noexcept = default;
TofuCertStore& TofuCertStore::operator=(TofuCertStore&&) noexcept = default;

Result<TofuCertStore, core::CoreError> TofuCertStore::open(const std::filesystem::path& db_path) {
    auto impl = std::make_unique<Impl>();
    const std::string path_str = db_path.string();
    const int rc = sqlite3_open_v2(
        path_str.c_str(),
        &impl->db,
        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
        nullptr);
    if (rc != SQLITE_OK || impl->db == nullptr || core::SchemaMigrator::migrate(impl->db).is_err()) {
        return make_err(core::CoreError::DatabaseError);
    }
    return TofuCertStore(std::move(impl));
}

Result<TofuCheckResult, core::CoreError> TofuCertStore::verify_or_pin(
    std::string_view host,
    std::uint16_t port,
    std::string_view fingerprint_sha256,
    std::string_view subject,
    std::string_view expires_at,
    const privacy::DocumentPrivacyContext& privacy_ctx) {

    const std::string low_host = to_lower_ascii(host);
    const std::string low_fp = to_lower_ascii(fingerprint_sha256);
    const std::int64_t now = now_unix_ms();
    const bool allow_disk = privacy::PersistenceGuard::allow_disk_write(privacy_ctx);

    TofuRecord observed;
    observed.host = low_host;
    observed.port = port;
    observed.fingerprint_sha256 = low_fp;
    observed.subject = std::string(subject);
    observed.expires_at = std::string(expires_at);
    observed.first_seen_ms = now;
    observed.last_seen_ms = now;
    observed.ephemeral_ram_only = !allow_disk;

    std::lock_guard lock(impl_->mutex);

    if (!allow_disk) {
        const std::string key = make_ram_key(low_host, port);
        if (auto it = impl_->ram_pins.find(key); it != impl_->ram_pins.end()) {
            if (it->second.fingerprint_sha256 == low_fp) {
                it->second.last_seen_ms = now;
                return TofuCheckResult{TofuStatus::Matched, it->second, std::nullopt};
            }
            return TofuCheckResult{TofuStatus::Mismatch, observed, it->second};
        }
        impl_->ram_pins.emplace(key, observed);
        return TofuCheckResult{TofuStatus::FirstUsePinned, observed, std::nullopt};
    }

    if (auto existing = impl_->load_disk_pin(low_host, port); existing.has_value()) {
        if (existing->fingerprint_sha256 == low_fp) {
            existing->last_seen_ms = now;
            (void)impl_->upsert_disk_pin(*existing);
            return TofuCheckResult{TofuStatus::Matched, *existing, std::nullopt};
        }
        return TofuCheckResult{TofuStatus::Mismatch, observed, *existing};
    }

    if (!impl_->upsert_disk_pin(observed)) {
        return make_err(core::CoreError::DatabaseError);
    }
    return TofuCheckResult{TofuStatus::FirstUsePinned, observed, std::nullopt};
}

Result<std::monostate, core::CoreError> TofuCertStore::trust_new_fingerprint(
    const TofuRecord& new_record,
    const privacy::DocumentPrivacyContext& privacy_ctx) {

    TofuRecord rec = new_record;
    rec.host = to_lower_ascii(rec.host);
    rec.fingerprint_sha256 = to_lower_ascii(rec.fingerprint_sha256);
    const std::int64_t now = now_unix_ms();
    if (rec.first_seen_ms == 0) rec.first_seen_ms = now;
    rec.last_seen_ms = now;

    const bool allow_disk = privacy::PersistenceGuard::allow_disk_write(privacy_ctx);
    rec.ephemeral_ram_only = !allow_disk;

    std::lock_guard lock(impl_->mutex);
    if (!allow_disk) {
        impl_->ram_pins[make_ram_key(rec.host, rec.port)] = std::move(rec);
        return std::monostate{};
    }
    if (!impl_->upsert_disk_pin(rec)) {
        return make_err(core::CoreError::DatabaseError);
    }
    return std::monostate{};
}

std::optional<TofuRecord> TofuCertStore::lookup(
    std::string_view host,
    std::uint16_t port,
    const privacy::DocumentPrivacyContext& privacy_ctx) const {
    const std::string low_host = to_lower_ascii(host);
    const bool allow_disk = privacy::PersistenceGuard::allow_disk_write(privacy_ctx);

    std::lock_guard lock(impl_->mutex);
    if (!allow_disk) {
        if (auto it = impl_->ram_pins.find(make_ram_key(low_host, port)); it != impl_->ram_pins.end()) {
            return it->second;
        }
        return std::nullopt;
    }
    return impl_->load_disk_pin(low_host, port);
}

void TofuCertStore::clear_ephemeral_pins() noexcept {
    std::lock_guard lock(impl_->mutex);
    impl_->ram_pins.clear();
}

std::size_t TofuCertStore::persisted_pin_count() const {
    std::lock_guard lock(impl_->mutex);
    if (impl_->db == nullptr) return 0;
    StmtGuard stmt;
    if (sqlite3_prepare_v2(impl_->db, "SELECT COUNT(*) FROM tofu_certs;", -1, &stmt.stmt, nullptr) != SQLITE_OK) {
        return 0;
    }
    if (sqlite3_step(stmt.stmt) == SQLITE_ROW) {
        return static_cast<std::size_t>(sqlite3_column_int64(stmt.stmt, 0));
    }
    return 0;
}

} // namespace xanadu::net
