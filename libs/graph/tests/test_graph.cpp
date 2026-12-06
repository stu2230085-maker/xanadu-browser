#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <xanadu/core/buffer_store.hpp>
#include <xanadu/core/document.hpp>
#include <xanadu/core/link_store.hpp>
#include <xanadu/graph/knowledge_graph.hpp>

#include <cmath>
#include <memory>

using namespace xanadu;
using namespace xanadu::graph;

TEST_CASE("KnowledgeGraph URI normalization, origin classification, and label compaction") {
    CHECK(normalize_graph_uri("https://example.org/page#fnv:0123456789abcdef") == "https://example.org/page");
    CHECK(normalize_graph_uri("gemini://capsule.example/doc#sha256:deadbeef") == "gemini://capsule.example/doc");

    CHECK(classify_uri_origin("https://en.wikipedia.org/wiki/Project_Xanadu") == NodeOrigin::Web);
    CHECK(classify_uri_origin("gopher://gopher.floodgap.com/1/world") == NodeOrigin::Gopher);
    CHECK(classify_uri_origin("gemini://geminiprotocol.net/") == NodeOrigin::Gemini);
    CHECK(classify_uri_origin("http://duckduckgogg42xjoc72x3sjasowoarfbgcmvfimaftt6twagswzczad.onion/") == NodeOrigin::Onion);
    CHECK(classify_uri_origin("gemini://hiddenexampleaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa.onion/") == NodeOrigin::Onion);
    CHECK(classify_uri_origin("xanadu://notes/research") == NodeOrigin::XanaduNote);
    CHECK(classify_uri_origin("file:///tmp/test.html") == NodeOrigin::LocalFile);

    CHECK(make_short_label("xanadu://notes/research") == "notes/research");
    CHECK(make_short_label("https://example.org/very/deep/path/to/some_long_article_name.html").size() <= 36);
}

TEST_CASE("KnowledgeGraph builds unified multi-protocol graph from LinkStore including standalone notes and image crops") {
    auto db = core::LinkStore::open(":memory:").value();
    auto store = std::make_shared<core::BufferStore>();

    auto web_doc = core::XanaduDocument::create_immutable_snapshot(
        "https://example.org/xanadu", "Xanadu", core::DocumentOriginKind::WebHtml,
        "Hypertext transclusion universe", store).value();
    auto gopher_doc = core::XanaduDocument::create_immutable_snapshot(
        "gopher://gopher.floodgap.com/0/about", "Gopher", core::DocumentOriginKind::GopherText,
        "Classic Gopher menu", store).value();

    auto note = core::XanaduDocument::create_mutable_note("xanadu://notes/synth", "Synthesis", store);
    REQUIRE(note->insert_utf8(0, "Quote: ").is_ok());
    REQUIRE(note->transclude(note->byte_length(), core::SpanRef{web_doc->id(), 0, 9}).is_ok());
    REQUIRE(db.save_xanadu_document(*note).is_ok());

    auto standalone = core::XanaduDocument::create_mutable_note("xanadu://notes/island", "Island", store);
    REQUIRE(standalone->insert_utf8(0, "Solo thought").is_ok());
    REQUIRE(db.save_xanadu_document(*standalone).is_ok());

    REQUIRE(db.put_link(
        core::SpanRef{web_doc->id(), 0, 5},
        core::SpanRef{gopher_doc->id(), 0, 5},
        core::LinkType::Hyperlink).is_ok());
    REQUIRE(db.put_image_transclusion(
        note->id(), 0,
        core::ImageSpanRef{gopher_doc->id(), "https://example.org/fig.png", {0.0f, 0.0f, 0.5f, 0.5f}}).is_ok());

    CHECK(db.list_all_links().value().size() == 2);
    CHECK(db.list_all_image_transclusions().value().size() == 1);

    const auto g = KnowledgeGraph::build_from_link_store(db);
    CHECK(g.node_count() == 4);
    CHECK(g.edge_count() == 3);

    const auto note_idx = g.find_node("xanadu://notes/synth");
    const auto web_idx = g.find_node("https://example.org/xanadu");
    const auto gopher_idx = g.find_node("gopher://gopher.floodgap.com/0/about");
    const auto island_idx = g.find_node("xanadu://notes/island");

    REQUIRE(note_idx.has_value());
    REQUIRE(web_idx.has_value());
    REQUIRE(gopher_idx.has_value());
    REQUIRE(island_idx.has_value());

    CHECK(g.nodes()[*note_idx].origin == NodeOrigin::XanaduNote);
    CHECK(g.nodes()[*web_idx].origin == NodeOrigin::Web);
    CHECK(g.nodes()[*gopher_idx].origin == NodeOrigin::Gopher);
    CHECK(g.nodes()[*note_idx].transclusion_degree == 2);
    CHECK(g.neighbors_of(*note_idx).size() == 2);
    CHECK(g.neighbors_of(*island_idx).empty());
    CHECK(g.nodes()[*note_idx].cluster_id == g.nodes()[*web_idx].cluster_id);
    CHECK(g.nodes()[*note_idx].cluster_id != g.nodes()[*island_idx].cluster_id);
}

TEST_CASE("KnowledgeGraph force-directed layout is deterministic, finite, respects pins, and separates nodes") {
    auto make_graph = []() {
        KnowledgeGraph g;
        (void)g.add_edge("xanadu://notes/a", "https://example.org/1", core::LinkType::Transclusion);
        (void)g.add_edge("xanadu://notes/a", "https://example.org/2", core::LinkType::Hyperlink);
        (void)g.add_edge("https://example.org/1", "gopher://gopher.floodgap.com/1/", core::LinkType::Hyperlink);
        (void)g.add_node("gemini://geminiprotocol.net/");
        g.init_deterministic_layout(12345ULL);
        return g;
    };

    auto g1 = make_graph();
    auto g2 = make_graph();
    const float e1 = g1.solve(140, 0.01f);
    const float e2 = g2.solve(140, 0.01f);

    CHECK(std::isfinite(e1));
    CHECK(e1 == doctest::Approx(e2));
    REQUIRE(g1.node_count() == 5);

    for (std::size_t i = 0; i < g1.node_count(); ++i) {
        CHECK(std::isfinite(g1.nodes()[i].x));
        CHECK(std::isfinite(g1.nodes()[i].y));
        CHECK(g1.nodes()[i].x == doctest::Approx(g2.nodes()[i].x));
        CHECK(g1.nodes()[i].y == doctest::Approx(g2.nodes()[i].y));
    }

    for (std::size_t i = 0; i < g1.node_count(); ++i) {
        for (std::size_t j = i + 1; j < g1.node_count(); ++j) {
            const float dx = g1.nodes()[i].x - g1.nodes()[j].x;
            const float dy = g1.nodes()[i].y - g1.nodes()[j].y;
            CHECK(std::sqrt(dx * dx + dy * dy) > 10.0f);
        }
    }

    const auto hit = g1.hit_test(g1.nodes()[0].x, g1.nodes()[0].y);
    REQUIRE(hit.has_value());
    CHECK(*hit == 0);
    CHECK_FALSE(g1.hit_test(99999.0f, 99999.0f).has_value());

    g1.nodes_mut()[0].pinned = true;
    const float pin_x = g1.nodes()[0].x;
    const float pin_y = g1.nodes()[0].y;
    (void)g1.solve(30, 0.0f);
    CHECK(g1.nodes()[0].x == doctest::Approx(pin_x));
    CHECK(g1.nodes()[0].y == doctest::Approx(pin_y));

    const auto bounds = g1.compute_bounds();
    CHECK(bounds.width() > 0.0f);
    CHECK(bounds.height() > 0.0f);
}

TEST_CASE("KnowledgeGraph computes connected clusters and undirected shortest paths") {
    KnowledgeGraph g;
    (void)g.add_edge("xanadu://notes/a", "https://example.org/b", core::LinkType::Transclusion);
    (void)g.add_edge("https://example.org/b", "gopher://gopher.floodgap.com/c", core::LinkType::Hyperlink);
    (void)g.add_edge("gopher://gopher.floodgap.com/c", "gemini://capsule.example/d", core::LinkType::Hyperlink);
    (void)g.add_edge("xanadu://notes/isolated1", "https://isolated.example/2", core::LinkType::Hyperlink);

    CHECK(g.compute_clusters() == 2U);

    const auto a = g.find_node("xanadu://notes/a").value();
    const auto b = g.find_node("https://example.org/b").value();
    const auto c = g.find_node("gopher://gopher.floodgap.com/c").value();
    const auto d = g.find_node("gemini://capsule.example/d").value();
    const auto iso = g.find_node("xanadu://notes/isolated1").value();

    CHECK(g.nodes()[a].cluster_id == g.nodes()[d].cluster_id);
    CHECK(g.nodes()[a].cluster_id != g.nodes()[iso].cluster_id);

    const auto path = g.shortest_path(a, d);
    REQUIRE(path.size() == 4);
    CHECK(path[0] == a);
    CHECK(path[1] == b);
    CHECK(path[2] == c);
    CHECK(path[3] == d);

    CHECK(g.shortest_path(a, a).size() == 1);
    CHECK(g.shortest_path(a, iso).empty());
}
