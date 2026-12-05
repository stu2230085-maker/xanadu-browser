#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <xanadu/engine/workspace.hpp>
#include <xanadu/net/fetcher.hpp>

#include <chrono>
#include <filesystem>
#include <cstring>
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

TEST_CASE("Workspace runs Tor control requests asynchronously and applies completions in tick") {
    net::CurlGlobalGuard curl_guard;
    engine::Workspace ws(":memory:", 1);
    ws.init_default_workspace();

    privacy::TorControlConfig offline_ctrl;
    offline_ctrl.host = "127.0.0.1";
    offline_ctrl.port = 1;
    offline_ctrl.timeout_ms = 1000;
    ws.privacy_manager()->set_control_config(offline_ctrl);

    const auto rotate_start = std::chrono::steady_clock::now();
    REQUIRE(ws.request_rotate_tor_circuits_async());
    CHECK(std::chrono::steady_clock::now() - rotate_start < std::chrono::milliseconds(250));
    CHECK(ws.tor_control_busy());

    // Wait up to 2000ms (> timeout_ms) so Windows loopback TCP refuse latency never causes flakes.
    for (int i = 0; i < 200 && ws.tor_control_busy(); ++i) {
        ws.tick();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    ws.tick();
    CHECK_FALSE(ws.tor_control_busy());
    CHECK(ws.privacy_manager()->current_isolation_epoch() == 2);
    CHECK(ws.active_tab()->status_message.find("ControlPort offline") != std::string::npos);

    const auto refresh_start = std::chrono::steady_clock::now();
    REQUIRE(ws.request_refresh_tor_status_async());
    CHECK(std::chrono::steady_clock::now() - refresh_start < std::chrono::milliseconds(250));
    CHECK(ws.tor_control_busy());

    for (int i = 0; i < 200 && ws.tor_control_busy(); ++i) {
        ws.tick();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    ws.tick();
    CHECK_FALSE(ws.tor_control_busy());
    CHECK_FALSE(ws.last_tor_status().connected);
    CHECK(ws.last_tor_status().summary == "ControlPort offline");
    CHECK(ws.active_tab()->status_message == "ControlPort offline");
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

TEST_CASE("Workspace supports rectangular image transclusion, ImageSizeProvider, and Tor image purge") {
    net::CurlGlobalGuard curl_guard;
    const auto db_path = std::filesystem::temp_directory_path() / "xanadu_test_engine_img.sqlite3";
    std::filesystem::remove(db_path);

    engine::Workspace ws(db_path, 1);
    ws.init_default_workspace();

    // Put a synthetic 400x200 image into RAM ImageCache (and an ephemeral Tor image)
    media::DecodedImage clearnet_img;
    clearnet_img.width = 400;
    clearnet_img.height = 200;
    clearnet_img.rgba_pixels.assign(400 * 200 * 4, 0x80);
    clearnet_img.ephemeral_tor = false;
    ws.image_cache()->put("https://paper.example/fig1.png", std::move(clearnet_img));

    media::DecodedImage onion_img;
    onion_img.width = 16;
    onion_img.height = 16;
    onion_img.rgba_pixels.assign(16 * 16 * 4, 0xFF);
    onion_img.ephemeral_tor = true;
    ws.image_cache()->put("http://hidden.onion/secret.png", std::move(onion_img));

    const core::DocumentId src_doc_id = ws.panes()[0].tabs()[0].document->id();
    const core::ImageSpanRef src_crop{
        src_doc_id,
        "https://paper.example/fig1.png",
        core::NormalizedRect{0.25f, 0.0f, 0.50f, 0.50f}
    };

    // Transclude cropped region into Pane 1's mutable xanadu:// note
    REQUIRE(ws.transclude_image_into_tab(1, 0, src_crop, "Cropped Figure 1"));

    // Verify LinkStore persisted the image transclusion
    const auto stored = ws.link_store()->get_image_backlinks(src_doc_id);
    REQUIRE(stored.is_ok());
    REQUIRE(stored.value().size() == 1);
    CHECK(stored.value()[0].target_image.image_uri == "https://paper.example/fig1.png");
    CHECK(stored.value()[0].target_image.crop.w == doctest::Approx(0.50f));

    // Verify TabState layout picks up real dimensions via Workspace::make_image_size_provider()
    layout::FixedWidthTextMeasurer measurer;
    auto& note_tab = ws.panes()[1].tabs()[0];
    note_tab.ensure_layout_up_to_date(
        ws.layout_engine(), measurer, 600.0f, ws.settings().layer_mask(), false,
        ws.make_image_size_provider(), ws.image_cache_epoch());
    REQUIRE(note_tab.layout_cache.images.size() == 1);
    // 400x200 * (0.50 x 0.50) = 200x100
    CHECK(note_tab.layout_cache.images[0].doc_rect.w == doctest::Approx(200.0f));
    CHECK(note_tab.layout_cache.images[0].doc_rect.h == doctest::Approx(100.0f));
    REQUIRE(note_tab.layout_cache.images[0].transclusion_source.has_value());

    // Rotating Tor circuits must purge ephemeral Tor image while keeping clearnet image
    (void)ws.rotate_tor_circuits();
    CHECK(ws.image_cache()->get("http://hidden.onion/secret.png") == nullptr);
    CHECK(ws.image_cache()->get("https://paper.example/fig1.png") != nullptr);

    std::filesystem::remove(db_path);
}

TEST_CASE("Workspace captures snapshots and opens side-by-side DiffView across Panes 0 and 1") {
    net::CurlGlobalGuard curl_guard;
    const auto db_path = std::filesystem::temp_directory_path() / "xanadu_test_engine_diff.sqlite3";
    std::filesystem::remove(db_path);

    engine::Workspace ws(db_path, 1);
    ws.init_default_workspace();
    REQUIRE(ws.snapshot_store() != nullptr);

    privacy::DocumentPrivacyContext ctx;
    ctx.canonical_uri = "https://versioned.example/article";
    ctx.host = "versioned.example";

    auto d1 = core::XanaduDocument::create_immutable_snapshot(
        ctx.canonical_uri, "Article v1", core::DocumentOriginKind::WebHtml,
        "Header line\nMoved section\nOriginal sentence here.\n", ws.buffer_store()).value();
    auto d2 = core::XanaduDocument::create_immutable_snapshot(
        ctx.canonical_uri, "Article v2", core::DocumentOriginKind::WebHtml,
        "Header line\nOriginal sentence revised here.\nMoved section\n", ws.buffer_store()).value();

    const auto c1 = ws.snapshot_store()->capture_snapshot(*d1, ctx, 1000);
    const auto c2 = ws.snapshot_store()->capture_snapshot(*d2, ctx, 2000);
    REQUIRE(c1.is_ok());
    REQUIRE(c2.is_ok());

    const auto snaps = ws.list_snapshots_for_uri(ctx.canonical_uri);
    REQUIRE(snaps.size() == 2);

    REQUIRE(ws.open_diff_view(c1.value().snapshot_id, c2.value().snapshot_id));
    REQUIRE(ws.active_diff().has_value());
    CHECK(ws.active_diff()->moved_count == 1);
    CHECK(ws.active_diff()->modified_count == 1);
    CHECK(ws.panes()[0].active_tab()->document->id() == ws.active_diff()->old_doc_id);
    CHECK(ws.panes()[1].active_tab()->document->id() == ws.active_diff()->new_doc_id);

    std::filesystem::remove(db_path);
}

TEST_CASE("Workspace builds and navigates xanadu://graph knowledge graph from LinkStore") {
    net::CurlGlobalGuard curl_guard;
    engine::Workspace ws(":memory:", 1);
    ws.init_default_workspace();

    const core::DocumentId welcome_id = ws.panes()[0].tabs()[0].document->id();
    REQUIRE(ws.transclude_into_tab(1, 0, core::SpanRef{welcome_id, 0, 14}));

    ws.navigate_tab(0, 0, "xanadu://graph", true);
    const auto& g = ws.knowledge_graph();
    CHECK(g.node_count() >= 2);
    CHECK(g.edge_count() >= 1);
    CHECK(g.find_node("xanadu://notes/scratchpad").has_value());
    CHECK(g.find_node("https://xanadu.local/welcome").has_value());
    REQUIRE(ws.panes()[0].tabs()[0].document != nullptr);
    CHECK(ws.panes()[0].tabs()[0].current_uri.host == "graph");
}

TEST_CASE("Workspace wires ExtensionHost onBeforeFetch, onIngest, and CommandBus hooks") {
    net::CurlGlobalGuard curl_guard;
    engine::Workspace ws(":memory:", 2);
    ws.init_default_workspace();

    const auto loaded = ws.load_extension_script("ws_test_ext", R"JS(
        xanaduExt.onBeforeFetch(function(req) {
            if (req.host === "blocked-by-ext.example") {
                return { block: true, reason: "Blocked in workspace test" };
            }
            return null;
        });
        xanaduExt.onIngest(function(doc) {
            doc.setTitle("EXT:" + doc.title);
        });
        xanaduExt.registerCommand("ext.ws_mark", "Mark Workspace Doc", function(doc) {
            if (doc) doc.setTitle("CMD:" + doc.title);
        });
    )JS");
    REQUIRE(loaded.ok);

    // 1. onBeforeFetch blocks navigation immediately without enqueueing fetch
    ws.navigate_tab(0, 0, "https://blocked-by-ext.example/page", true);
    CHECK_FALSE(ws.panes()[0].tabs()[0].is_loading);
    CHECK(ws.panes()[0].tabs()[0].status_message.find("Blocked in workspace test") != std::string::npos);

    // 2. onIngest transforms ingested fixture title
    const std::string html_uri = fixture_file_uri("wiki_article.html");
    ws.navigate_tab(0, 0, html_uri, true);
    pump_until_loaded(ws, 0, 0);
    REQUIRE(ws.panes()[0].tabs()[0].document != nullptr);
    CHECK(ws.panes()[0].tabs()[0].document->title().starts_with("EXT:"));

    // 3. Extension command runs through CommandBus on the active tab document
    ws.set_active_pane_index(0);
    CHECK(ws.command_bus().execute("ext.ws_mark"));
    CHECK(ws.panes()[0].tabs()[0].document->title().starts_with("CMD:EXT:"));
}
