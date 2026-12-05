#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <xanadu/core/buffer_store.hpp>
#include <xanadu/core/document.hpp>
#include <xanadu/foundation/utf8.hpp>
#include <xanadu/search/search_index.hpp>

#include <memory>
#include <string>

using namespace xanadu;

TEST_CASE("SearchIndex FTS5 trigram indexes Japanese/English and returns exact UTF-8 SpanRefs") {
    auto idx_res = search::SearchIndex::open(":memory:");
    REQUIRE(idx_res.is_ok());
    auto& idx = idx_res.value();
    CHECK(idx.fts5_enabled());

    auto store = std::make_shared<core::BufferStore>();

    auto web_doc = core::XanaduDocument::create_immutable_snapshot(
        "https://example.org/xanadu",
        "ザナドゥ設計ノート",
        core::DocumentOriginKind::WebHtml,
        "ハイパーテキストの原点であるトランスクルージョンは、参照による光の知識結合を実現します。",
        store).value();

    auto gopher_doc = core::XanaduDocument::create_immutable_snapshot(
        "gopher://gopher.floodgap.com/0/about",
        "Gopher Archive",
        core::DocumentOriginKind::GopherText,
        "Classic Gopher plain text archive with fast search capabilities.",
        store).value();

    auto note_doc = core::XanaduDocument::create_mutable_note(
        "xanadu://notes/research", "Research Memo", store);
    REQUIRE(note_doc->insert_utf8(0, "検索テスト: QX と 全文検索 の検証メモ。").is_ok());

    privacy::DocumentPrivacyContext clear_ctx{"https://example.org/xanadu", "example.org"};
    CHECK(idx.index_document(*web_doc, clear_ctx).value() == search::IndexOutcome::Indexed);
    CHECK(idx.index_document(*gopher_doc, {"gopher://gopher.floodgap.com/0/about", "gopher.floodgap.com"}).value() ==
          search::IndexOutcome::Indexed);
    CHECK(idx.index_document(*note_doc, {"xanadu://notes/research", "notes"}).value() ==
          search::IndexOutcome::Indexed);
    CHECK(idx.document_count().value() == 3);

    SUBCASE("3+ char Japanese query uses FTS5 trigram and returns exact SpanRef") {
        auto hits = idx.search(search::SearchQuery{"トランスクルージョン"});
        REQUIRE(hits.is_ok());
        REQUIRE(hits.value().size() == 1);
        const auto& h = hits.value()[0];
        CHECK_FALSE(h.used_short_query_fallback);
        CHECK(h.matched_span.doc_id == web_doc->id());
        const auto slice = web_doc->text_slice(
            core::LogicalRange{h.matched_span.byte_offset, h.matched_span.end_offset()});
        REQUIRE(slice.is_ok());
        CHECK(slice.value() == "トランスクルージョン");
        CHECK(foundation::utf8::is_valid(h.snippet_utf8));
    }

    SUBCASE("1-char and 2-char Japanese/ASCII queries use short fallback and return exact SpanRefs") {
        auto h1 = idx.search(search::SearchQuery{"光"});
        REQUIRE(h1.is_ok());
        REQUIRE(h1.value().size() == 1);
        CHECK(h1.value()[0].used_short_query_fallback);
        const auto s1 = web_doc->text_slice(
            core::LogicalRange{h1.value()[0].matched_span.byte_offset, h1.value()[0].matched_span.end_offset()});
        REQUIRE(s1.is_ok());
        CHECK(s1.value() == "光");

        auto h2 = idx.search(search::SearchQuery{"検索"});
        REQUIRE(h2.is_ok());
        REQUIRE(h2.value().size() == 1);
        CHECK(h2.value()[0].used_short_query_fallback);
        CHECK(h2.value()[0].matched_span.doc_id == note_doc->id());
        const auto s2 = note_doc->text_slice(
            core::LogicalRange{h2.value()[0].matched_span.byte_offset, h2.value()[0].matched_span.end_offset()});
        REQUIRE(s2.is_ok());
        CHECK(s2.value() == "検索");

        auto h_ascii = idx.search(search::SearchQuery{"qx"});
        REQUIRE(h_ascii.is_ok());
        REQUIRE(h_ascii.value().size() == 1);
        CHECK(h_ascii.value()[0].used_short_query_fallback);
        CHECK(h_ascii.value()[0].matched_span.doc_id == note_doc->id());
    }

    SUBCASE("Origin kind bitmask filters protocols in SQL before LIMIT") {
        // Add 10 high-scoring WebHtml docs containing "search" and "qx" so post-LIMIT filtering would miss Gopher.
        for (int i = 0; i < 10; ++i) {
            const std::string uri = "https://example.org/many/" + std::to_string(i);
            auto d = core::XanaduDocument::create_immutable_snapshot(
                uri,
                "search search qx doc " + std::to_string(i),
                core::DocumentOriginKind::WebHtml,
                "search search search qx web filler " + std::to_string(i),
                store).value();
            REQUIRE(idx.index_document(*d, {uri, "example.org"}).is_ok());
        }

        // FTS5 path with tight limit=1 must still find the sole GopherText doc
        search::SearchQuery q_fts;
        q_fts.text = "search";
        q_fts.origin_kind_mask = 1U << static_cast<std::uint32_t>(core::DocumentOriginKind::GopherText);
        q_fts.limit = 1;
        auto hits_fts = idx.search(q_fts);
        REQUIRE(hits_fts.is_ok());
        REQUIRE(hits_fts.value().size() == 1);
        CHECK(hits_fts.value()[0].canonical_uri == "gopher://gopher.floodgap.com/0/about");

        // Short-query LIKE path with tight limit=1 must still find the XanaduNote doc
        search::SearchQuery q_short;
        q_short.text = "qx";
        q_short.origin_kind_mask = 1U << static_cast<std::uint32_t>(core::DocumentOriginKind::XanaduNote);
        q_short.limit = 1;
        auto hits_short = idx.search(q_short);
        REQUIRE(hits_short.is_ok());
        REQUIRE(hits_short.value().size() == 1);
        CHECK(hits_short.value()[0].canonical_uri == "xanadu://notes/research");
    }

    SUBCASE("Updating and removing documents keeps FTS5 index synchronized") {
        REQUIRE(note_doc->insert_utf8(note_doc->byte_length(), " 追加キーワード").is_ok());
        CHECK(idx.index_document(*note_doc, {"xanadu://notes/research", "notes"}).value() ==
              search::IndexOutcome::Indexed);
        auto updated = idx.search(search::SearchQuery{"追加キーワード"});
        REQUIRE(updated.is_ok());
        CHECK(updated.value().size() == 1);

        REQUIRE(idx.remove_document(note_doc->id()).is_ok());
        auto after_rm = idx.search(search::SearchQuery{"追加キーワード"});
        REQUIRE(after_rm.is_ok());
        CHECK(after_rm.value().empty());
    }
}

TEST_CASE("SearchIndex strictly skips ephemeral Tor and .onion documents unless opted in") {
    auto idx = search::SearchIndex::open(":memory:").value();
    auto store = std::make_shared<core::BufferStore>();

    auto onion_doc = core::XanaduDocument::create_immutable_snapshot(
        "http://duckduckgogg42xjoc72x3sjasowoarfbgcmvfimaftt6twagswzczad.onion/secret",
        "Onion Capsule",
        core::DocumentOriginKind::WebHtml,
        "Secret hidden service phrase topsecretphrase",
        store).value();

    privacy::DocumentPrivacyContext tor_ctx;
    tor_ctx.canonical_uri = onion_doc->canonical_uri();
    tor_ctx.host = "duckduckgogg42xjoc72x3sjasowoarfbgcmvfimaftt6twagswzczad.onion";
    tor_ctx.routed_via_tor = true;
    tor_ctx.ephemeral_tor_session = true;
    tor_ctx.user_opted_in_tor_persistence = false;

    auto res = idx.index_document(*onion_doc, tor_ctx);
    REQUIRE(res.is_ok());
    CHECK(res.value() == search::IndexOutcome::SkippedEphemeralTor);
    CHECK(idx.document_count().value() == 0);
    CHECK(idx.search(search::SearchQuery{"topsecretphrase"}).value().empty());

    // Only persists when user explicitly opts in
    tor_ctx.user_opted_in_tor_persistence = true;
    auto opted = idx.index_document(*onion_doc, tor_ctx);
    REQUIRE(opted.is_ok());
    CHECK(opted.value() == search::IndexOutcome::Indexed);
    CHECK(idx.search(search::SearchQuery{"topsecretphrase"}).value().size() == 1);
}
