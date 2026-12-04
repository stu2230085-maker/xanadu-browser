#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <xanadu/core/buffer_store.hpp>
#include <xanadu/core/document.hpp>
#include <xanadu/core/link_store.hpp>
#include <xanadu/layout/bridge_geometry.hpp>
#include <xanadu/layout/layout_engine.hpp>
#include <xanadu/layout/text_measurer.hpp>
#include <xanadu/net/fetcher.hpp>
#include <xanadu/net/uri.hpp>
#include <xanadu/protocols/ingest_router.hpp>

#include <filesystem>
#include <fstream>
#include <string>

using namespace xanadu;

namespace {

std::vector<std::uint8_t> read_fixture(std::string_view name) {
    const std::filesystem::path p = std::filesystem::path(XANADU_FIXTURES_DIR) / name;
    std::ifstream ifs(p, std::ios::binary);
    REQUIRE(ifs.good());
    return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(ifs), std::istreambuf_iterator<char>());
}

} // namespace

TEST_CASE("Step 6 E2E: Transclude from HTTPS HTML + Gopher menu into xanadu:// note, restart, and verify bridge ribbons") {
    const auto tmp_db = std::filesystem::temp_directory_path() / "xanadu_e2e_workflow.sqlite3";
    std::error_code ec;
    std::filesystem::remove(tmp_db, ec);

    core::DocumentId html_doc_id;
    core::DocumentId gopher_doc_id;
    core::SpanRef html_quote_span;
    core::SpanRef gopher_quote_span;
    std::string expected_note_text;

    // Session 1: Ingest HTTPS HTML (Pane 1) + Gophermap (Pane 2), transclude both into xanadu://notes/research, save & exit
    {
        auto store = std::make_shared<core::BufferStore>();
        auto db = core::LinkStore::open(tmp_db).value();

        net::FetchResponse html_resp;
        html_resp.final_uri = net::parse_uri("https://en.wikipedia.org/wiki/Project_Xanadu").value();
        html_resp.mime_type = "text/html";
        html_resp.raw_bytes = read_fixture("wiki_article.html");
        auto html_doc = ingest::ingest_response(html_resp, store).value().document;
        html_doc_id = html_doc->id();

        net::FetchResponse gopher_resp;
        gopher_resp.final_uri = net::parse_uri("gopher://gopher.floodgap.com/").value();
        gopher_resp.mime_type = "text/gopher-menu";
        gopher_resp.raw_bytes = read_fixture("floodgap_style.gophermap");
        auto gopher_doc = ingest::ingest_response(gopher_resp, store).value().document;
        gopher_doc_id = gopher_doc->id();

        const std::string html_text = html_doc->text_all();
        const std::string html_phrase = "トランスクルージョン";
        const auto h_pos = static_cast<std::uint32_t>(html_text.find(html_phrase));
        REQUIRE(h_pos != std::string::npos);
        html_quote_span = core::SpanRef{html_doc_id, h_pos, static_cast<std::uint32_t>(html_phrase.size())};

        const std::string gopher_text = gopher_doc->text_all();
        const std::string gopher_phrase = "Why Gopher Matters";
        const auto g_pos = static_cast<std::uint32_t>(gopher_text.find(gopher_phrase));
        REQUIRE(g_pos != std::string::npos);
        gopher_quote_span = core::SpanRef{gopher_doc_id, g_pos, static_cast<std::uint32_t>(gopher_phrase.size())};

        auto note = core::XanaduDocument::create_mutable_note("xanadu://notes/research", "Research Synthesis", store);
        REQUIRE(note->insert_utf8(0, "WWWより: ").is_ok());
        REQUIRE(note->transclude(note->byte_length(), html_quote_span).is_ok());
        REQUIRE(note->insert_utf8(note->byte_length(), "\nGopherより: ").is_ok());
        REQUIRE(note->transclude(note->byte_length(), gopher_quote_span).is_ok());
        REQUIRE(note->insert_utf8(note->byte_length(), "\n結論: 統一モデルで両者を接続できる。").is_ok());

        core::StandoffAnnotation user_hl;
        user_hl.range = core::LogicalRange{0, static_cast<std::uint32_t>(std::string("WWWより:").size())};
        user_hl.kind = core::AnnotationKind::UserHighlight;
        user_hl.layer = core::AnnotationLayer::UserNotes;
        user_hl.marker_or_note = "key-source";
        REQUIRE(note->add_annotation(std::move(user_hl)).is_ok());

        expected_note_text = note->text_all();
        REQUIRE(db.save_xanadu_document(*note).is_ok());
    }

    // Session 2: Simulate full browser restart (brand-new BufferStore, reopen SQLite DB)
    {
        auto fresh_store = std::make_shared<core::BufferStore>();
        auto db = core::LinkStore::open(tmp_db).value();

        auto restored_res = db.load_xanadu_document("xanadu://notes/research", fresh_store);
        REQUIRE(restored_res.is_ok());
        const auto& restored_note = *restored_res.value();

        CHECK(restored_note.text_all() == expected_note_text);
        CHECK(restored_note.annotations().live_count() == 1);

        // Verify bidirectional backlinks exist for BOTH the HTTPS origin and the Gopher origin
        CHECK(db.get_backlinks(html_doc_id).value().size() == 1);
        CHECK(db.get_backlinks(gopher_doc_id).value().size() == 1);

        // Re-open the HTTPS page in Pane 1 and compute live bridge ribbon to restored_note in Pane 2
        net::FetchResponse html_resp;
        html_resp.final_uri = net::parse_uri("https://en.wikipedia.org/wiki/Project_Xanadu").value();
        html_resp.mime_type = "text/html";
        html_resp.raw_bytes = read_fixture("wiki_article.html");
        auto html_doc = ingest::ingest_response(html_resp, fresh_store).value().document;

        layout::FixedWidthTextMeasurer measurer;
        layout::LayoutEngine engine;
        layout::LayoutConfig cfg;
        cfg.viewport_width = 400.0f;

        const auto left_layout = engine.layout_document(*html_doc, measurer, cfg);
        const auto right_layout = engine.layout_document(restored_note, measurer, cfg);

        const auto left_rects = left_layout.span_rects.rects_for_origin_span(*html_doc, html_quote_span, measurer);
        const auto right_rects = right_layout.span_rects.rects_for_origin_span(restored_note, html_quote_span, measurer);
        REQUIRE(!left_rects.empty());
        REQUIRE(!right_rects.empty());

        const layout::PaneViewportGeometry left_vp{layout::Rect{0.0f, 40.0f, 400.0f, 600.0f}, 0.0f};
        const layout::PaneViewportGeometry right_vp{layout::Rect{444.0f, 40.0f, 400.0f, 600.0f}, 0.0f};
        const auto ribbon = layout::compute_bridge_ribbon(
            left_rects, left_vp, right_rects, right_vp, core::LinkType::Transclusion);
        CHECK(ribbon.left_state == layout::EndpointPinState::Visible);
        CHECK(ribbon.right_state == layout::EndpointPinState::Visible);
        CHECK(ribbon.draw_cross_curve);
        CHECK(layout::tessellate_bridge_ribbon(ribbon, 24).size() == 24);
    }

    std::filesystem::remove(tmp_db, ec);
}
