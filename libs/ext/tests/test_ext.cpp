#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <xanadu/core/buffer_store.hpp>
#include <xanadu/core/document.hpp>
#include <xanadu/ext/extension_host.hpp>
#include <xanadu/ext/vim_navigator.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>

using namespace xanadu;

TEST_CASE("VimNavigator handles motions, gg prefix, and 'f' visible link hint follow mode") {
    ext::VimNavigator vim;
    CHECK(vim.enabled());
    CHECK(vim.mode() == ext::VimMode::Normal);

    CHECK(vim.handle_char('j').kind == ext::VimActionKind::ScrollBy);
    CHECK(vim.handle_char('j').delta_y > 0.0f);
    CHECK(vim.handle_char('k').delta_y < 0.0f);
    CHECK(vim.handle_char('G').kind == ext::VimActionKind::ScrollBottom);
    CHECK(vim.handle_char('h').kind == ext::VimActionKind::FocusPrevPane);
    CHECK(vim.handle_char('l').kind == ext::VimActionKind::FocusNextPane);
    CHECK(vim.handle_char('H').kind == ext::VimActionKind::GoBack);
    CHECK(vim.handle_char('L').kind == ext::VimActionKind::GoForward);
    CHECK(vim.handle_char(':').kind == ext::VimActionKind::OpenCommandPalette);
    CHECK(vim.handle_char('/').kind == ext::VimActionKind::OpenSearch);

    // Two-key 'gg' scrolls to top
    CHECK(vim.handle_char('g').kind == ext::VimActionKind::None);
    CHECK(vim.pending_keys() == "g");
    CHECK(vim.handle_char('g').kind == ext::VimActionKind::ScrollTop);
    CHECK(vim.pending_keys().empty());

    // Build synthetic layout with 3 links (2 visible, 1 scrolled off-screen)
    layout::LayoutOutput lay;
    layout::TextRunItem r1;
    r1.doc_rect = {16.0f, 40.0f, 120.0f, 20.0f};
    r1.href = "https://example.org/first";
    layout::TextRunItem r2;
    r2.doc_rect = {16.0f, 90.0f, 140.0f, 20.0f};
    r2.href = "gopher://gopher.floodgap.com/";
    layout::TextRunItem r_offscreen;
    r_offscreen.doc_rect = {16.0f, 2000.0f, 100.0f, 20.0f};
    r_offscreen.href = "https://example.org/offscreen";
    lay.text_runs = {r1, r2, r_offscreen};

    layout::PaneViewportGeometry vp;
    vp.screen_rect = {0.0f, 0.0f, 640.0f, 400.0f};
    vp.scroll_y = 0.0f;

    const auto enter = vim.handle_char('f', &lay, &vp);
    CHECK(enter.kind == ext::VimActionKind::EnterHintMode);
    CHECK(vim.mode() == ext::VimMode::HintFollow);
    REQUIRE(vim.active_hints().size() == 2);
    CHECK(vim.active_hints()[0].label == "a");
    CHECK(vim.active_hints()[1].label == "s");

    // Pressing 's' immediately navigates to the second visible link and exits hint mode
    const auto nav = vim.handle_char('s');
    CHECK(nav.kind == ext::VimActionKind::NavigateHref);
    CHECK(nav.target_href == "gopher://gopher.floodgap.com/");
    CHECK(vim.mode() == ext::VimMode::Normal);

    // Escape exits hint mode cleanly
    REQUIRE(vim.handle_char('f', &lay, &vp).kind == ext::VimActionKind::EnterHintMode);
    CHECK(vim.handle_escape().kind == ext::VimActionKind::ExitHintMode);
    CHECK(vim.mode() == ext::VimMode::Normal);
}

TEST_CASE("ExtensionHost runs sandboxed onBeforeFetch, onIngest, and custom commands safely") {
    ext::ExtensionSandboxConfig cfg;
    cfg.hook_timeout = std::chrono::milliseconds(80);
    ext::ExtensionHost host(cfg);

    const std::string ext_script = R"JS(
        xanaduExt.onBeforeFetch(function(req) {
            if (req.host === "blocked.example") {
                return { block: true, reason: "Custom ad rule" };
            }
            if (req.uri === "https://old.example/doc") {
                return { redirectUrl: "https://new.example/doc" };
            }
            if (req.host === "evil-redir.example") {
                return { redirectUrl: "file:///etc/passwd" };
            }
            if (req.host === "onion-leak.example") {
                return { redirectUrl: "http://hiddenaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa.onion/" };
            }
            return null;
        });

        xanaduExt.onIngest(function(doc) {
            doc.hideSelector(".promo");
            doc.annotate(0, 6, "ext-mark");
        });

        xanaduExt.registerCommand("ext.tag_title", "Prefix Title [EXT]", function(doc) {
            if (doc) {
                doc.setTitle("[EXT] " + doc.title);
                xanaduExt.log("titled:" + doc.uri);
            }
        });
    )JS";

    const auto loaded = host.load_script("demo_ext", ext_script);
    REQUIRE(loaded.ok);
    REQUIRE(host.loaded_extensions().size() == 1);

    // 1. onBeforeFetch block & safe redirect
    const auto d_block = host.run_before_fetch("https://blocked.example/x", "https", "blocked.example");
    CHECK(d_block.blocked);
    CHECK(d_block.block_reason == "Custom ad rule");

    const auto d_redir = host.run_before_fetch("https://old.example/doc", "https", "old.example");
    CHECK_FALSE(d_redir.blocked);
    REQUIRE(d_redir.redirect_uri.has_value());
    CHECK(*d_redir.redirect_uri == "https://new.example/doc");

    // 2. Security guard: unsafe file:// and clearnet -> .onion redirects MUST be rejected
    const auto d_file = host.run_before_fetch("https://evil-redir.example/", "https", "evil-redir.example");
    CHECK_FALSE(d_file.redirect_uri.has_value());
    const auto d_onion = host.run_before_fetch("https://onion-leak.example/", "https", "onion-leak.example");
    CHECK_FALSE(d_onion.redirect_uri.has_value());

    // 3. onIngest hides matching .promo annotation and adds UserHighlight
    auto store = std::make_shared<core::BufferStore>();
    auto doc = core::XanaduDocument::create_immutable_snapshot(
        "https://example.org/article", "Article", core::DocumentOriginKind::WebHtml,
        "Xanadu Browser Promo Banner", store).value();
    core::StandoffAnnotation promo;
    promo.range = core::LogicalRange{15, 27};
    promo.kind = core::AnnotationKind::Container;
    promo.tag_name = "div";
    promo.classes = {"promo"};
    const auto promo_id = doc->add_annotation(std::move(promo)).value();

    const std::size_t muts = host.run_on_ingest(*doc);
    CHECK(muts == 2); // 1 hidden + 1 annotation
    REQUIRE(doc->annotations().get(promo_id) != nullptr);
    CHECK(doc->annotations().get(promo_id)->hidden);
    CHECK(doc->annotations().live_count() == 2);

    // 4. Custom command registered and executable
    const auto cmds = host.registered_commands();
    REQUIRE(cmds.size() == 1);
    CHECK(cmds[0].id == "ext.tag_title");
    const auto inv = host.invoke_command("ext.tag_title", doc.get());
    REQUIRE(inv.ok);
    CHECK(doc->title() == "[EXT] Article");

    // 5. Infinite loop inside extension hook terminates cleanly via interrupt timeout
    const auto bad_ext = host.load_script("spin_ext", "while (true) {}");
    CHECK_FALSE(bad_ext.ok);
}

TEST_CASE("ExtensionHost loads sorted .js files from an extensions directory") {
    const auto dir = std::filesystem::temp_directory_path() / "xanadu_test_ext_dir";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);

    {
        std::ofstream ofs(dir / "01_hello.js");
        ofs << "xanaduExt.registerCommand('dir.hello', 'Hello From Dir', function(){});";
    }

    ext::ExtensionHost host;
    CHECK(host.load_directory(dir) == 1);
    REQUIRE(host.registered_commands().size() == 1);
    CHECK(host.registered_commands()[0].id == "dir.hello");

    std::filesystem::remove_all(dir, ec);
}
