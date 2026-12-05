#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <xanadu/core/buffer_store.hpp>
#include <xanadu/core/document.hpp>
#include <xanadu/core/link_store.hpp>
#include <xanadu/mcp/mcp_server.hpp>
#include <xanadu/mcp/mini_json.hpp>
#include <xanadu/search/search_index.hpp>
#include <xanadu/versioning/snapshot_store.hpp>

#include <filesystem>
#include <memory>
#include <sstream>
#include <string>

using namespace xanadu;
using namespace xanadu::mcp;

TEST_CASE("MiniJson parses and serializes UTF-8, escapes, nested objects, and rejects malformed input") {
    const std::string raw = R"({"id":1,"text":"日本語 \"Xanadu\"\n\u3042","arr":[true,false,null,42.5]})";
    const auto parsed = parse_json(raw);
    REQUIRE(parsed.is_ok());
    const auto& obj = parsed.value();
    CHECK(obj.find("id")->as_int64() == 1);
    CHECK(obj.find("text")->as_string() == "日本語 \"Xanadu\"\nあ");
    REQUIRE(obj.find("arr")->as_array() != nullptr);
    CHECK(obj.find("arr")->as_array()->size() == 4);

    // Round-trip dump -> re-parse
    const auto reparsed = parse_json(obj.dump());
    REQUIRE(reparsed.is_ok());
    CHECK(reparsed.value().find("text")->as_string() == "日本語 \"Xanadu\"\nあ");

    CHECK(parse_json("").is_err());
    CHECK(parse_json("{\"unterminated").is_err());
    CHECK(parse_json("{} trailing").is_err());
}

TEST_CASE("McpServer handles initialize, tools/list, search_fts5, create_transclusion_note, backlinks, and graph") {
    const auto db_path = std::filesystem::temp_directory_path() / "xanadu_test_mcp_bridge.sqlite3";
    std::error_code ec;
    std::filesystem::remove(db_path, ec);

    // Seed database with an indexed web snapshot
    core::DocumentId source_doc_id;
    std::uint32_t quote_offset = 0;
    std::uint32_t quote_length = 0;
    {
        auto store = std::make_shared<core::BufferStore>();
        auto doc = core::XanaduDocument::create_immutable_snapshot(
            "https://example.org/xanadu-paper",
            "Xanadu Paper",
            core::DocumentOriginKind::WebHtml,
            "Project Xanadu enables zero-copy transclusion across WWW and Gopher.",
            store).value();
        source_doc_id = doc->id();

        const std::string full = doc->text_all();
        const std::string phrase = "zero-copy transclusion";
        quote_offset = static_cast<std::uint32_t>(full.find(phrase));
        quote_length = static_cast<std::uint32_t>(phrase.size());

        privacy::DocumentPrivacyContext ctx{"https://example.org/xanadu-paper", "example.org"};
        auto si = search::SearchIndex::open(db_path).value();
        REQUIRE(si.index_document(*doc, ctx).is_ok());

        auto ss = versioning::SnapshotStore::open(db_path).value();
        REQUIRE(ss.capture_snapshot(*doc, ctx, 1000).is_ok());
    }

    // Open MCP server against the persisted DB (simulating standalone xanadu-cli mcp process)
    auto srv_res = McpServer::open(db_path);
    REQUIRE(srv_res.is_ok());
    auto& srv = srv_res.value();

    // 1. initialize
    const auto init_resp = srv.handle_json_rpc(R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{}})");
    REQUIRE(init_resp.has_value());
    const auto init_json = parse_json(*init_resp).value();
    CHECK(init_json.find("result")->find("serverInfo")->find("name")->as_string() == "xanadu-browser");

    // 2. notification returns no response
    CHECK_FALSE(srv.handle_json_rpc(R"({"jsonrpc":"2.0","method":"notifications/initialized"})").has_value());

    // 3. tools/list advertises all 6 tools
    const auto list_resp = srv.handle_json_rpc(R"({"jsonrpc":"2.0","id":2,"method":"tools/list"})");
    REQUIRE(list_resp.has_value());
    const auto list_json = parse_json(*list_resp).value();
    REQUIRE(list_json.find("result")->find("tools")->as_array() != nullptr);
    CHECK(list_json.find("result")->find("tools")->as_array()->size() == 6);

    // 4. search_fts5 locates the exact SpanRef
    const auto search_resp = srv.handle_json_rpc(
        R"({"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"search_fts5","arguments":{"query":"transclusion"}}})");
    REQUIRE(search_resp.has_value());
    const auto search_outer = parse_json(*search_resp).value();
    CHECK_FALSE(search_outer.find("result")->find("isError")->as_bool(true));
    const auto search_payload = parse_json(
        (*search_outer.find("result")->find("content")->as_array())[0].find("text")->as_string()).value();
    REQUIRE(search_payload.find("hits")->as_array()->size() == 1);
    CHECK((*search_payload.find("hits")->as_array())[0].find("docId")->as_string() == source_doc_id.value);

    // 5. create_transclusion_note hydrates source buffer from SnapshotStore and saves live transclusion note
    const std::string create_req =
        R"({"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"create_transclusion_note","arguments":{)"
        R"("uri":"xanadu://notes/ai-summary","title":"AI Research Summary","intro_text":"Key finding:",)"
        R"("spans":[{"doc_id":")" + source_doc_id.value +
        R"(","offset":)" + std::to_string(quote_offset) +
        R"(,"length":)" + std::to_string(quote_length) + R"(}]}}})";
    const auto create_resp = srv.handle_json_rpc(create_req);
    REQUIRE(create_resp.has_value());
    const auto create_outer = parse_json(*create_resp).value();
    CHECK_FALSE(create_outer.find("result")->find("isError")->as_bool(true));
    const auto create_payload = parse_json(
        (*create_outer.find("result")->find("content")->as_array())[0].find("text")->as_string()).value();
    CHECK(create_payload.find("transcludedSpans")->as_int64() == 1);

    // 6. get_active_document_spans on the created note shows the PieceTable transclusion origin
    const auto spans_resp = srv.handle_json_rpc(
        R"({"jsonrpc":"2.0","id":5,"method":"tools/call","params":{"name":"get_active_document_spans","arguments":{"uri":"xanadu://notes/ai-summary"}}})");
    REQUIRE(spans_resp.has_value());
    const auto spans_outer = parse_json(*spans_resp).value();
    const auto spans_payload = parse_json(
        (*spans_outer.find("result")->find("content")->as_array())[0].find("text")->as_string()).value();
    CHECK(spans_payload.find("textUtf8")->as_string().find("zero-copy transclusion") != std::string_view::npos);

    // 7. get_backlinks on source_doc_id returns the newly created note!
    const std::string bl_req =
        R"({"jsonrpc":"2.0","id":6,"method":"tools/call","params":{"name":"get_backlinks","arguments":{"doc_id":")" +
        source_doc_id.value + R"("}}})";
    const auto bl_resp = srv.handle_json_rpc(bl_req);
    REQUIRE(bl_resp.has_value());
    const auto bl_outer = parse_json(*bl_resp).value();
    const auto bl_payload = parse_json(
        (*bl_outer.find("result")->find("content")->as_array())[0].find("text")->as_string()).value();
    REQUIRE(bl_payload.find("backlinks")->as_array()->size() == 1);
    CHECK((*bl_payload.find("backlinks")->as_array())[0].find("sourceDocId")->as_string() == "xanadu://notes/ai-summary");

    // 8. get_knowledge_graph sees both nodes and the transclusion edge
    const auto graph_resp = srv.handle_json_rpc(
        R"({"jsonrpc":"2.0","id":7,"method":"tools/call","params":{"name":"get_knowledge_graph","arguments":{}}})");
    REQUIRE(graph_resp.has_value());
    const auto graph_outer = parse_json(*graph_resp).value();
    const auto graph_payload = parse_json(
        (*graph_outer.find("result")->find("content")->as_array())[0].find("text")->as_string()).value();
    CHECK(graph_payload.find("nodeCount")->as_int64() == 2);
    CHECK(graph_payload.find("edgeCount")->as_int64() == 1);

    // 9. run_stdio supports both newline-delimited and Content-Length framed messages
    {
        const std::string msg1 = R"({"jsonrpc":"2.0","id":10,"method":"ping"})";
        const std::string msg2 = R"({"jsonrpc":"2.0","id":11,"method":"ping"})";
        std::istringstream iss(
            msg1 + "\n" +
            "Content-Length: " + std::to_string(msg2.size()) + "\r\n\r\n" + msg2);
        std::ostringstream oss;
        srv.run_stdio(iss, oss);
        const std::string out_str = oss.str();
        CHECK(out_str.find("\"id\":10") != std::string::npos);
        CHECK(out_str.find("Content-Length:") != std::string::npos);
        CHECK(out_str.find("\"id\":11") != std::string::npos);
    }

    std::filesystem::remove(db_path, ec);
}
