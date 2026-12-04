#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <xanadu/engine/workspace.hpp>
#include <xanadu/net/fetcher.hpp>

#include <chrono>
#include <filesystem>
#include <string>
#include <thread>

using namespace xanadu;

namespace {

std::string fixture_file_uri(std::string_view filename) {
    const std::filesystem::path p = std::filesystem::path(XANADU_FIXTURES_DIR) / filename;
    std::string generic = p.generic_string();
    return (!generic.empty() && generic.front() == '/') ? ("file://" + generic) : ("file:///" + generic);
}

void pump_until_loaded(engine::Workspace& ws, std::size_t pane_idx, std::size_t tab_idx) {
    for (int i = 0; i < 200; ++i) {
        ws.tick();
        if (!ws.panes()[pane_idx].tabs()[tab_idx].is_loading) {
            return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

} // namespace

TEST_CASE("NavigationHistory back/forward stack and truncation") {
    engine::NavigationHistory hist;
    CHECK_FALSE(hist.can_go_back());
    CHECK_FALSE(hist.can_go_forward());

    hist.push("https://a.example/");
    hist.push("https://b.example/");
    hist.push("https://c.example/");
    CHECK(hist.can_go_back());
    CHECK(hist.go_back().value() == "https://b.example/");
    CHECK(hist.can_go_forward());

    // Pushing a new URL after going back discards forward entries
    hist.push("https://d.example/");
    CHECK_FALSE(hist.can_go_forward());
    CHECK(hist.current().value() == "https://d.example/");
}

TEST_CASE("Workspace multi-tab navigation, transclusion, session restore, and .onion ephemeral exclusion") {
    net::CurlGlobalGuard curl_guard;
    const auto tmp_db = std::filesystem::temp_directory_path() / "xanadu_test_engine_session.sqlite3";
    std::error_code ec;
    std::filesystem::remove(tmp_db, ec);

    const std::string html_uri = fixture_file_uri("wiki_article.html");
    const std::string gopher_uri = fixture_file_uri("floodgap_style.gophermap");

    // Session 1: Open HTML & Gopher in multi-tab pane 0, add an ephemeral .onion tab, transclude into pane 1 note, save
    {
        engine::Workspace ws(tmp_db, 2);
        ws.init_default_workspace();
        REQUIRE(ws.panes().size() == 2);

        ws.navigate_tab(0, 0, html_uri, true);
        pump_until_loaded(ws, 0, 0);
        REQUIRE(ws.panes()[0].tabs()[0].document != nullptr);
        CHECK(ws.panes()[0].tabs()[0].document->title() == "Project Xanadu - テスト記事");

        auto* tab2 = ws.new_tab_in_pane(0, gopher_uri);
        REQUIRE(tab2 != nullptr);
        pump_until_loaded(ws, 0, 1);
        REQUIRE(ws.panes()[0].tabs()[1].document != nullptr);

        // Add an ephemeral .onion tab (must NOT be persisted to SessionStore when persist_tor_history=false)
        auto* onion_tab = ws.new_tab_in_pane(0, {});
        REQUIRE(onion_tab != nullptr);
        onion_tab->current_uri = net::parse_uri("http://duckduckgogg42xjoc72x3sjasowoarfbgcmvfimaftt6twagswzczad.onion/").value();
        onion_tab->address_input = onion_tab->current_uri.canonical_str();
        onion_tab->ephemeral_tor_session = true;

        // Transclude from HTML tab into pane 1 scratchpad note
        const auto& html_doc = *ws.panes()[0].tabs()[0].document;
        const std::string text = html_doc.text_all();
        const auto pos = static_cast<std::uint32_t>(text.find("トランスクルージョン"));
        REQUIRE(pos != std::string::npos);
        const core::SpanRef quote{html_doc.id(), pos, static_cast<std::uint32_t>(std::string("トランスクルージョン").size())};
        CHECK(ws.transclude_into_tab(1, 0, quote));

        ws.save_session();
    }

    // Session 2: Restart Workspace and verify session restoration & .onion exclusion
    {
        engine::Workspace ws(tmp_db, 2);
        CHECK(ws.restore_session_or_default());
        REQUIRE(ws.panes().size() == 2);

        // Pane 0 should have restored ONLY the 2 non-onion tabs (HTML + Gopher)
        REQUIRE(ws.panes()[0].tabs().size() == 2);
        CHECK(ws.panes()[0].tabs()[0].address_input == html_uri);
        CHECK(ws.panes()[0].tabs()[1].address_input == gopher_uri);

        // Pane 1 note should contain the persisted transclusion
        REQUIRE(ws.panes()[1].tabs()[0].document != nullptr);
        CHECK(ws.panes()[1].tabs()[0].document->text_all().find("トランスクルージョン") != std::string::npos);
    }

    std::filesystem::remove(tmp_db, ec);
}

TEST_CASE("CommandBus registers, filters, and executes commands") {
    engine::CommandBus bus;
    int fired = 0;
    bus.register_command({"pane.split", "Split Pane", "Ctrl+Shift+P", [&]() { ++fired; }});
    bus.register_command({"tor.newnym", "New Tor Circuit (NEWNYM)", "", [&]() { fired += 10; }});

    const auto matches = bus.filter("tor");
    REQUIRE(matches.size() == 1);
    CHECK(matches[0]->id == "tor.newnym");
    CHECK(bus.execute("tor.newnym"));
    CHECK(fired == 10);
    CHECK_FALSE(bus.execute("nonexistent.cmd"));
}

TEST_CASE("Workspace integrates PrivacyManager, Tor routing mode, and NEWNYM epoch rotation") {
    net::CurlGlobalGuard curl_guard;
    engine::Workspace ws(":memory:", 1);
    ws.init_default_workspace();

    REQUIRE(ws.privacy_manager() != nullptr);
    CHECK(ws.privacy_manager()->routing_mode() == privacy::RoutingMode::AutoOnion);
    CHECK(ws.privacy_manager()->current_isolation_epoch() == 1);

    // Switching to TorOnly enables JS timer quantization globally
    ws.privacy_manager()->set_routing_mode(privacy::RoutingMode::TorOnly);
    CHECK(ws.privacy_manager()->should_quantize_js_timers(false));

    // Point ControlPort to an unreachable port so rotate_tor_circuits falls back cleanly to local epoch bump
    privacy::TorControlConfig offline_ctrl;
    offline_ctrl.host = "127.0.0.1";
    offline_ctrl.port = 1;
    offline_ctrl.timeout_ms = 200;
    ws.privacy_manager()->set_control_config(offline_ctrl);

    const std::string msg = ws.rotate_tor_circuits();
    CHECK(ws.privacy_manager()->current_isolation_epoch() == 2);
    CHECK(msg.find("epoch") != std::string::npos);
}

TEST_CASE("Workspace indexes ingested fixtures and serves xanadu://search?q=... with span jump") {
    net::CurlGlobalGuard curl_guard;
    const std::string html_uri = fixture_file_uri("wiki_article.html");

    engine::Workspace ws(":memory:", 2);
    ws.init_default_workspace();
    ws.navigate_tab(0, 0, html_uri, true);
    pump_until_loaded(ws, 0, 0);
    REQUIRE_FALSE(ws.panes()[0].tabs()[0].is_loading);

    const auto hits = ws.search_documents("トランスクルージョン");
    REQUIRE(hits.size() >= 1);
    CHECK(hits[0].canonical_uri == html_uri);

    // Navigate to xanadu://search?q=... and verify generated search results document
    ws.navigate_tab(1, 0, "xanadu://search?q=トランスクルージョン", true);
    REQUIRE(ws.panes()[1].tabs()[0].document != nullptr);
    CHECK(ws.panes()[1].tabs()[0].document->text_all().find(html_uri) != std::string::npos);

    // Jump directly to hit and verify pending_highlight_range sets selection_range
    ws.open_search_hit(1, hits[0]);
    pump_until_loaded(ws, 1, 0);
    REQUIRE(ws.panes()[1].tabs()[0].selection_range.has_value());
    CHECK(ws.panes()[1].tabs()[0].selection_range->start_byte == hits[0].matched_span.byte_offset);
}


