#pragma once

#include <xanadu/core/buffer_store.hpp>
#include <xanadu/core/document.hpp>
#include <xanadu/core/span.hpp>
#include <xanadu/foundation/result.hpp>
#include <xanadu/privacy/persistence_guard.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace xanadu::versioning {

enum class VersioningError : std::uint8_t {
    DatabaseError,
    NotFound,
    InvalidArgument
};

enum class SnapshotOutcome : std::uint8_t {
    Inserted,
    Deduplicated,
    SkippedEphemeralTor
};

struct SnapshotMeta {
    std::int64_t snapshot_id{0};
    std::string canonical_uri;
    core::DocumentId doc_id;
    std::string title;
    core::DocumentOriginKind origin_kind{core::DocumentOriginKind::WebHtml};
    std::int64_t captured_at_ms{0};
    std::size_t byte_length{0};
};

struct CaptureResult {
    SnapshotOutcome outcome{SnapshotOutcome::Inserted};
    std::int64_t snapshot_id{0};
};

// SQLite-backed Time-Travel snapshot repository with content-hash deduplication
// and strict PersistenceGuard enforcement (zero disk writes for ephemeral Tor / .onion).
class SnapshotStore {
public:
    static Result<SnapshotStore, VersioningError> open(const std::filesystem::path& db_path);

    ~SnapshotStore();
    SnapshotStore(SnapshotStore&&) noexcept;
    SnapshotStore& operator=(SnapshotStore&&) noexcept;

    SnapshotStore(const SnapshotStore&) = delete;
    SnapshotStore& operator=(const SnapshotStore&) = delete;

    // Captures a document snapshot unless blocked by PersistenceGuard or already stored with the same doc_id.
    // Pass now_unix_ms == 0 to use current wall-clock time.
    [[nodiscard]] Result<CaptureResult, VersioningError> capture_snapshot(
        const core::XanaduDocument& doc,
        const privacy::DocumentPrivacyContext& privacy_ctx,
        std::int64_t now_unix_ms = 0);

    // Lists snapshots for a canonical URI ordered newest-first.
    [[nodiscard]] Result<std::vector<SnapshotMeta>, VersioningError> list_snapshots(
        std::string_view canonical_uri,
        std::size_t limit = 64) const;

    // Reconstructs an immutable XanaduDocument from a stored snapshot_id.
    [[nodiscard]] Result<std::unique_ptr<core::XanaduDocument>, VersioningError> load_snapshot(
        std::int64_t snapshot_id,
        std::shared_ptr<core::BufferStore> buffer_store) const;

    // Deletes snapshots older than cutoff_unix_ms; returns number of deleted rows.
    [[nodiscard]] Result<std::size_t, VersioningError> prune_older_than(std::int64_t cutoff_unix_ms);

private:
    struct Impl;
    explicit SnapshotStore(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

} // namespace xanadu::versioning
