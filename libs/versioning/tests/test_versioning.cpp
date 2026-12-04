#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <xanadu/core/buffer_store.hpp>
#include <xanadu/core/document.hpp>
#include <xanadu/versioning/diff_engine.hpp>
#include <xanadu/versioning/snapshot_store.hpp>

#include <memory>
#include <string>

using namespace xanadu::core;
using namespace xanadu::privacy;
using namespace xanadu::versioning;

TEST_CASE("SnapshotStore deduplicates identical reloads, tracks versions, and prunes old snapshots") {
    auto buf = std::make_shared<BufferStore>();
    auto store_res = SnapshotStore::open(":memory:");
    REQUIRE(store_res.is_ok());
    auto store = std::move(store_res.value());

    DocumentPrivacyContext clearnet_ctx;
    clearnet_ctx.canonical_uri = "https://spec.example/xanadu";
    clearnet_ctx.host = "spec.example";
    clearnet_ctx.routed_via_tor = false;
    clearnet_ctx.ephemeral_tor_session = false;

    auto v1 = XanaduDocument::create_immutable_snapshot(
        "https://spec.example/xanadu", "Spec v1", DocumentOriginKind::WebHtml,
        "Alpha paragraph.\nBeta paragraph.\n", buf).value();

    // 1. First capture inserts
    auto c1 = store.capture_snapshot(*v1, clearnet_ctx, 1000);
    REQUIRE(c1.is_ok());
    CHECK(c1.value().outcome == SnapshotOutcome::Inserted);
    const std::int64_t id1 = c1.value().snapshot_id;
    CHECK(id1 > 0);

    // 2. Identical reload deduplicates (same snapshot_id, no extra row)
    auto c1_dup = store.capture_snapshot(*v1, clearnet_ctx, 2000);
    REQUIRE(c1_dup.is_ok());
    CHECK(c1_dup.value().outcome == SnapshotOutcome::Deduplicated);
    CHECK(c1_dup.value().snapshot_id == id1);

    // 3. Modified content inserts a second version
    auto v2 = XanaduDocument::create_immutable_snapshot(
        "https://spec.example/xanadu", "Spec v2", DocumentOriginKind::WebHtml,
        "Alpha paragraph.\nBeta paragraph revised.\nGamma paragraph.\n", buf).value();
    auto c2 = store.capture_snapshot(*v2, clearnet_ctx, 3000);
    REQUIRE(c2.is_ok());
    CHECK(c2.value().outcome == SnapshotOutcome::Inserted);
    const std::int64_t id2 = c2.value().snapshot_id;
    CHECK(id2 != id1);

    // 4. list_snapshots returns newest-first
    auto list_res = store.list_snapshots("https://spec.example/xanadu");
    REQUIRE(list_res.is_ok());
    REQUIRE(list_res.value().size() == 2);
    CHECK(list_res.value()[0].snapshot_id == id2);
    CHECK(list_res.value()[1].snapshot_id == id1);

    // 5. load_snapshot reconstructs exact original text
    auto loaded_v1 = store.load_snapshot(id1, buf);
    REQUIRE(loaded_v1.is_ok());
    CHECK(loaded_v1.value()->text_all() == "Alpha paragraph.\nBeta paragraph.\n");

    // 6. prune_older_than removes v1 (ts=1000) while preserving v2 (ts=3000)
    auto pruned = store.prune_older_than(2500);
    REQUIRE(pruned.is_ok());
    CHECK(pruned.value() == 1);
    CHECK(store.list_snapshots("https://spec.example/xanadu").value().size() == 1);
}

TEST_CASE("SnapshotStore enforces PersistenceGuard and skips .onion / ephemeral Tor documents") {
    auto buf = std::make_shared<BufferStore>();
    auto store = SnapshotStore::open(":memory:").value();

    const std::string onion_uri =
        "http://duckduckgogg42xjoc72x3sjasowoarfbgcmvfimaftt6twagswzczad.onion/secret";
    auto onion_doc = XanaduDocument::create_immutable_snapshot(
        onion_uri, "Hidden Page", DocumentOriginKind::WebHtml,
        "Sensitive onion page content.\n", buf).value();

    DocumentPrivacyContext tor_ctx;
    tor_ctx.canonical_uri = onion_uri;
    tor_ctx.host = "duckduckgogg42xjoc72x3sjasowoarfbgcmvfimaftt6twagswzczad.onion";
    tor_ctx.routed_via_tor = true;
    tor_ctx.ephemeral_tor_session = true;
    tor_ctx.user_opted_in_tor_persistence = false;

    auto skipped = store.capture_snapshot(*onion_doc, tor_ctx, 5000);
    REQUIRE(skipped.is_ok());
    CHECK(skipped.value().outcome == SnapshotOutcome::SkippedEphemeralTor);
    CHECK(skipped.value().snapshot_id == 0);
    CHECK(store.list_snapshots(onion_uri).value().empty());

    // Explicit opt-in allows snapshot capture
    tor_ctx.user_opted_in_tor_persistence = true;
    auto opted_in = store.capture_snapshot(*onion_doc, tor_ctx, 6000);
    REQUIRE(opted_in.is_ok());
    CHECK(opted_in.value().outcome == SnapshotOutcome::Inserted);
    CHECK(store.list_snapshots(onion_uri).value().size() == 1);
}

TEST_CASE("compute_document_diff detects Move, Modify, Delete, Insert across English and Japanese paragraphs") {
    auto buf = std::make_shared<BufferStore>();

    const std::string old_body =
        "Introduction: Xanadu preserves origin links across versions.\n"
        "Paragraph to be moved down to the bottom of the document.\n"
        "The quick brown fox jumps over the lazy dog in Tokyo.\n"
        "This obsolete paragraph will be deleted completely.\n"
        "日本語の段落はトランスクルージョン機能によって保持されます。\n";

    const std::string new_body =
        "Introduction: Xanadu preserves origin links across versions.\n"
        "The quick brown fox leaps over the lazy dog in Tokyo today.\n"
        "A brand new inserted conclusion explaining Gemini TOFU.\n"
        "日本語の段落はトランスクルージョン機能によって安全に保持されます。\n"
        "Paragraph to be moved down to the bottom of the document.\n";

    auto old_doc = XanaduDocument::create_immutable_snapshot(
        "https://diff.example/doc", "Old", DocumentOriginKind::WebHtml, old_body, buf).value();
    auto new_doc = XanaduDocument::create_immutable_snapshot(
        "https://diff.example/doc", "New", DocumentOriginKind::WebHtml, new_body, buf).value();

    const auto diff = compute_document_diff(*old_doc, *new_doc);

    CHECK(diff.unchanged_count == 1);
    CHECK(diff.moved_count == 1);
    CHECK(diff.modified_count == 2); // Both English & Japanese edited paragraphs
    CHECK(diff.deleted_count == 1);
    CHECK(diff.inserted_count == 1);

    bool verified_moved_span = false;
    bool verified_jp_modified = false;
    for (const auto& link : diff.links) {
        if (link.kind == DiffKind::Moved) {
            REQUIRE(link.old_span.has_value());
            REQUIRE(link.new_span.has_value());
            const auto old_slice = old_doc->text_slice({
                link.old_span->byte_offset, link.old_span->end_offset()}).value();
            const auto new_slice = new_doc->text_slice({
                link.new_span->byte_offset, link.new_span->end_offset()}).value();
            CHECK(old_slice == "Paragraph to be moved down to the bottom of the document.");
            CHECK(new_slice == old_slice);
            CHECK(link.old_span->byte_offset < link.new_span->byte_offset);
            verified_moved_span = true;
        } else if (link.kind == DiffKind::Modified) {
            REQUIRE(link.old_span.has_value());
            REQUIRE(link.new_span.has_value());
            const auto old_slice = old_doc->text_slice({
                link.old_span->byte_offset, link.old_span->end_offset()}).value();
            if (old_slice.find("日本語の段落") != std::string::npos) {
                CHECK(link.similarity >= 0.45f);
                verified_jp_modified = true;
            }
        }
    }
    CHECK(verified_moved_span);
    CHECK(verified_jp_modified);
}
