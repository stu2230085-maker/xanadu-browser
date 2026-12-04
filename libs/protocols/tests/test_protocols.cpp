#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <xanadu/core/buffer_store.hpp>
#include <xanadu/foundation/utf8.hpp>
#include <xanadu/protocols/encoding_normalizer.hpp>
#include <xanadu/protocols/gopher_ingest.hpp>
#include <xanadu/protocols/html_ingest.hpp>
#include <xanadu/protocols/ingest_router.hpp>
#include <xanadu/net/fetcher.hpp>
#include <xanadu/net/uri.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>

using namespace xanadu;

namespace {

std::vector<std::uint8_t> read_fixture_bytes(std::string_view name) {
    const std::filesystem::path p = std::filesystem::path(XANADU_FIXTURES_DIR) / name;
    std::ifstream ifs(p, std::ios::binary);
    REQUIRE(ifs.good());
    return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(ifs), std::istreambuf_iterator<char>());
}

} // namespace

TEST_CASE("HTML5 ingest extracts UTF-8 text, standoff annotations, resolved links, and inline scripts") {
    auto store = std::make_shared<core::BufferStore>();
    net::FetchResponse resp;
    resp.final_uri = net::parse_uri("https://example.org/mirror/xanadu.html").value();
    resp.mime_type = "text/html";
    resp.raw_bytes = read_fixture_bytes("wiki_article.html");

    auto out_res = ingest::ingest_response(resp, store);
    REQUIRE(out_res.is_ok());
    const auto& out = out_res.value();
    const auto& doc = *out.document;

    CHECK(doc.title() == "Project Xanadu - テスト記事");
    CHECK(doc.origin_kind() == core::DocumentOriginKind::WebHtml);
    const std::string text = doc.text_all();
    CHECK(core::utf8::is_valid(text));
    CHECK(text.find("Project Xanadu の設計思想") != std::string::npos);
    CHECK(text.find("トランスクルージョン") != std::string::npos);
    CHECK(text.find("console.log") == std::string::npos); // <script> must not leak into body text

    // Heading id + classes
    auto h1_id = doc.annotations().find_by_dom_id("headline");
    REQUIRE(h1_id.has_value());
    const auto* h1 = doc.annotations().get(*h1_id);
    REQUIRE(h1 != nullptr);
    CHECK(h1->kind == core::AnnotationKind::Heading);
    CHECK(h1->level_or_depth == 1);
    CHECK(h1->has_class("primary"));

    // display:none element preserved in annotations as hidden=true
    auto secret_id = doc.annotations().find_by_dom_id("secret");
    REQUIRE(secret_id.has_value());
    CHECK(doc.annotations().get(*secret_id)->hidden);

    // Chrome <nav> tagged is_chrome=true
    auto nav_id = doc.annotations().find_by_dom_id("top-nav");
    REQUIRE(nav_id.has_value());
    CHECK(doc.annotations().get(*nav_id)->is_chrome);

    // Outbound links resolved against <base href="https://en.wikipedia.org/wiki/Project_Xanadu">
    REQUIRE(out.outbound_links.size() == 2);
    CHECK(out.outbound_links[0].target_canonical_uri == "https://en.wikipedia.org/wiki/Main_Page");
    CHECK(out.outbound_links[1].target_canonical_uri == "https://en.wikipedia.org/wiki/Transclusion");

    // Inline script extracted
    REQUIRE(out.inline_scripts.size() == 1);
    CHECK(out.inline_scripts[0].find("xanadu-ready") != std::string::npos);
}

TEST_CASE("Gophermap (RFC 1436) converts into the exact same XanaduDocument schema") {
    auto store = std::make_shared<core::BufferStore>();
    net::FetchResponse resp;
    resp.final_uri = net::parse_uri("gopher://gopher.floodgap.com/").value();
    resp.mime_type = "text/gopher-menu";
    resp.raw_bytes = read_fixture_bytes("floodgap_style.gophermap");

    auto out_res = ingest::ingest_response(resp, store);
    REQUIRE(out_res.is_ok());
    const auto& out = out_res.value();
    const auto& doc = *out.document;

    CHECK(doc.origin_kind() == core::DocumentOriginKind::GopherMenu);
    const std::string text = doc.text_all();
    CHECK(text.find("Gopherpedia Index") != std::string::npos);
    CHECK(text.find("Project Xanadu on Web") != std::string::npos);
    CHECK(text.find("\n.\n") == std::string::npos); // Terminator "." must not appear in body

    // Outbound links include Gopher submenu, Gopher text, Search, and cross-protocol HTTPS ('h')
    REQUIRE(out.outbound_links.size() == 4);
    CHECK(out.outbound_links[0].target_canonical_uri == "gopher://gopher.floodgap.com/1/gopherpedia");
    CHECK(out.outbound_links[1].target_canonical_uri == "gopher://gopher.floodgap.com/0/gopher/relevance.txt");
    CHECK(out.outbound_links[2].target_canonical_uri == "gopher://gopher.floodgap.com/7/v2/vs");
    CHECK(out.outbound_links[3].target_canonical_uri == "https://xanadu.com/");

    // Non-navigable items ('3' Error, '9' Binary) exist as ListItem with navigable=false
    int non_nav_items = 0;
    for (const auto* ann : doc.annotations().all_live()) {
        if (ann->kind == core::AnnotationKind::ListItem && !ann->navigable) {
            ++non_nav_items;
        }
    }
    CHECK(non_nav_items == 2);
}

TEST_CASE("Gopher item type '0' plain text preserves tabs and is not parsed as a Gophermap") {
    auto store = std::make_shared<core::BufferStore>();
    net::FetchResponse resp;
    resp.final_uri = net::parse_uri("gopher://gopher.floodgap.com/0/gopher/relevance.txt").value();
    resp.mime_type = "text/plain";
    resp.raw_bytes = read_fixture_bytes("gopher_article.txt");

    auto out_res = ingest::ingest_response(resp, store);
    REQUIRE(out_res.is_ok());
    const auto& doc = *out_res.value().document;
    CHECK(doc.origin_kind() == core::DocumentOriginKind::GopherText);
    CHECK(doc.text_all().find("ColumnA\tColumnB\tColumnC") != std::string::npos);
    CHECK(out_res.value().outbound_links.empty());
}

TEST_CASE("Non-UTF-8 Shift_JIS HTML page converts cleanly into valid UTF-8 Japanese") {
    auto store = std::make_shared<core::BufferStore>();
    net::FetchResponse resp;
    resp.final_uri = net::parse_uri("https://legacy.example.jp/sjis.html").value();
    resp.mime_type = "text/html";
    resp.raw_bytes = read_fixture_bytes("shift_jis_page.html");

    auto out_res = ingest::ingest_response(resp, store);
    REQUIRE(out_res.is_ok());
    const auto& out = out_res.value();
    CHECK(out.document->title() == "日本語シフトJISページ");
    const std::string text = out.document->text_all();
    CHECK(core::utf8::is_valid(text));
    CHECK(text.find("シフトJISからの安全な変換") != std::string::npos);
    CHECK(text.find("文字化けせずに読めます") != std::string::npos);
}

TEST_CASE("Malformed HTML and extreme nesting do not crash or overflow stack") {
    auto store = std::make_shared<core::BufferStore>();

    SUBCASE("Malformed HTML fixture") {
        net::FetchResponse resp;
        resp.final_uri = net::parse_uri("https://broken.example.org/").value();
        resp.mime_type = "text/html";
        resp.raw_bytes = read_fixture_bytes("malformed_deep.html");

        auto out_res = ingest::ingest_response(resp, store);
        REQUIRE(out_res.is_ok());
        const std::string text = out_res.value().document->text_all();
        CHECK(text.find("Recovered text inside broken nest") != std::string::npos);
        CHECK(out_res.value().outbound_links.size() == 1);
    }

    SUBCASE("3,000-level deep <div> nesting stays iterative and safe") {
        std::string deep = "<html><body>";
        for (int i = 0; i < 3000; ++i) deep += "<div>";
        deep += "<p>Deep Leaf</p>";
        for (int i = 0; i < 3000; ++i) deep += "</div>";
        deep += "</body></html>";

        auto uri = net::parse_uri("https://deep.example.org/").value();
        auto out_res = ingest::ingest_html(uri, deep, store);
        REQUIRE(out_res.is_ok());
        CHECK(out_res.value().document->text_all().find("Deep Leaf") != std::string::npos);
    }
}

TEST_CASE("Gemtext (text/gemini) converts headings, links, lists, quotes, and pre blocks") {
    auto store = std::make_shared<core::BufferStore>();
    net::FetchResponse resp;
    resp.final_uri = net::parse_uri("gemini://capsule.example/index.gmi").value();
    resp.mime_type = "text/gemini";
    resp.raw_bytes = read_fixture_bytes("sample.gmi");

    auto out_res = ingest::ingest_response(resp, store);
    REQUIRE(out_res.is_ok());
    const auto& out = out_res.value();
    const auto& doc = *out.document;

    CHECK(doc.origin_kind() == core::DocumentOriginKind::GeminiText);
    CHECK(doc.title() == "Xanadu Gemini Capsule");
    REQUIRE(out.outbound_links.size() == 2);
    CHECK(out.outbound_links[0].target_canonical_uri == "gemini://capsule.example/docs/spec.gmi");
    CHECK(out.outbound_links[1].target_canonical_uri == "https://example.org/xanadu");

    int headings = 0, lists = 0, quotes = 0, pres = 0;
    for (const auto* ann : doc.annotations().all_live()) {
        if (ann->kind == core::AnnotationKind::Heading) ++headings;
        if (ann->kind == core::AnnotationKind::ListItem) ++lists;
        if (ann->kind == core::AnnotationKind::Blockquote) ++quotes;
        if (ann->kind == core::AnnotationKind::Preformatted) ++pres;
    }
    CHECK(headings == 2);
    CHECK(lists == 2);
    CHECK(quotes == 1);
    CHECK(pres == 1);
}

TEST_CASE("RSS 2.0 and Atom 1.0 XML feeds convert into navigable XanaduDocuments") {
    auto store = std::make_shared<core::BufferStore>();

    SUBCASE("RSS 2.0 fixture with CDATA and relative link resolution") {
        net::FetchResponse resp;
        resp.final_uri = net::parse_uri("https://example.org/feed.xml").value();
        resp.mime_type = "application/xml";
        resp.raw_bytes = read_fixture_bytes("sample_rss.xml");

        auto out_res = ingest::ingest_response(resp, store);
        REQUIRE(out_res.is_ok());
        const auto& out = out_res.value();
        CHECK(out.document->origin_kind() == core::DocumentOriginKind::Feed);
        CHECK(out.document->title() == "Xanadu Research RSS");
        REQUIRE(out.outbound_links.size() == 2);
        CHECK(out.outbound_links[0].target_canonical_uri == "https://example.org/posts/transclusion");
        CHECK(out.outbound_links[1].target_canonical_uri == "https://example.org/posts/gemini-tofu");
        const std::string text = out.document->text_all();
        CHECK(text.find("Zero-copy PieceTable references") != std::string::npos);
        CHECK(text.find("<b>") == std::string::npos);
    }

    SUBCASE("Atom 1.0 Japanese fixture") {
        net::FetchResponse resp;
        resp.final_uri = net::parse_uri("https://example.jp/atom.xml").value();
        resp.mime_type = "application/atom+xml";
        resp.raw_bytes = read_fixture_bytes("sample_atom.xml");

        auto out_res = ingest::ingest_response(resp, store);
        REQUIRE(out_res.is_ok());
        const auto& out = out_res.value();
        CHECK(out.document->origin_kind() == core::DocumentOriginKind::Feed);
        CHECK(out.document->title() == "ザナドゥ Atom フィード");
        REQUIRE(out.outbound_links.size() == 1);
        CHECK(out.outbound_links[0].target_canonical_uri == "https://example.jp/atom/1");
        CHECK(out.document->text_all().find("第1回 トランスクルージョン入門") != std::string::npos);
    }
}

TEST_CASE("HTML ingest extracts <img> (U+FFFC), <table> with colspan, and <math>/TeX") {
    auto store = std::make_shared<core::BufferStore>();
    const auto html_bytes = read_fixture_bytes("table_math_img.html");
    const std::string_view html(reinterpret_cast<const char*>(html_bytes.data()), html_bytes.size());
    const auto uri = net::parse_uri("https://paper.example/articles/xanadu.html").value();

    auto out_res = ingest::ingest_html(uri, html, store);
    REQUIRE(out_res.is_ok());
    const auto& doc = *out_res.value().document;

    int images = 0, tables = 0, rows = 0, cells = 0, header_cells = 0, math_inline = 0, math_block = 0;
    bool saw_colspan2 = false;
    std::string img_href;
    std::string img_anchor_text;
    std::string block_tex;
    std::string inline_mathml_tex;

    for (const auto* ann : doc.annotations().all_live()) {
        switch (ann->kind) {
            case core::AnnotationKind::Image:
                ++images;
                img_href = ann->href;
                img_anchor_text = doc.text_slice(ann->range).value();
                CHECK(ann->marker_or_note == "Xanadu Architecture Diagram");
                CHECK(ann->get_attr("width").value_or("") == "640");
                CHECK(ann->get_attr("height").value_or("") == "360");
                break;
            case core::AnnotationKind::Table: ++tables; break;
            case core::AnnotationKind::TableRow: ++rows; break;
            case core::AnnotationKind::TableCell:
                ++cells;
                if (ann->level_or_depth == 1) ++header_cells;
                if (ann->get_attr("colspan").value_or("") == "2") saw_colspan2 = true;
                break;
            case core::AnnotationKind::MathInline:
                ++math_inline;
                if (ann->tag_name == "math") inline_mathml_tex = ann->marker_or_note;
                break;
            case core::AnnotationKind::MathBlock:
                ++math_block;
                block_tex = ann->marker_or_note;
                break;
            default: break;
        }
    }

    CHECK(images == 1);
    CHECK(img_href == "https://paper.example/articles/figures/diagram.png");
    CHECK(img_anchor_text == core::kObjectReplacementCharUtf8);
    CHECK(tables == 1);
    CHECK(rows == 2);
    CHECK(cells == 5);
    CHECK(header_cells == 2);
    CHECK(saw_colspan2);
    CHECK(math_inline == 2);
    CHECK(math_block == 1);
    CHECK(inline_mathml_tex.find("\\frac{a+b}{\\sqrt{c}}") != std::string::npos);
    CHECK(block_tex.find("\\sum_{i=1}^{n}") != std::string::npos);
}


