#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <xanadu/core/buffer_store.hpp>
#include <xanadu/core/document.hpp>
#include <xanadu/core/link_store.hpp>
#include <xanadu/protocols/html_ingest.hpp>
#include <xanadu/js/js_runtime.hpp>
#include <xanadu/net/uri.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <cstring>

using namespace xanadu;

TEST_CASE("QuickJS-ng sandbox enforces 500ms/custom interrupt timeout on infinite loops and microtasks") {
    js::SandboxConfig cfg;
    cfg.timeout = std::chrono::milliseconds(60); // Fast deterministic timeout for CI
    js::JsSandboxContext rt(cfg);

    SUBCASE("Infinite while(true) loop terminates cleanly") {
        const auto res = rt.eval_script("while (true) {}");
        CHECK_FALSE(res.ok);
        CHECK(res.stats.timed_out);
        CHECK(res.stats.last_exec_ms >= 50.0);
        CHECK(res.stats.last_exec_ms < 2000.0);
    }

    SUBCASE("Infinite Promise microtask chain terminates cleanly") {
        const auto res = rt.eval_script("function spin(){ Promise.resolve().then(spin); } spin();");
        CHECK_FALSE(res.ok);
        CHECK(res.stats.timed_out);
    }
}

TEST_CASE("QuickJS-ng sandbox enforces 32MB memory cap, stack cap, and zero OS APIs") {
    js::SandboxConfig cfg;
    cfg.memory_limit_bytes = 8 * 1024 * 1024; // 8 MiB cap for fast test execution
    cfg.max_stack_bytes = 256 * 1024;
    js::JsSandboxContext rt(cfg);

    SUBCASE("Memory bomb fails cleanly without crashing host process (even inside try/catch)") {
        const auto res = rt.eval_script(R"JS(
            const chunks = [];
            try {
                while (true) {
                    chunks.push("A".repeat(1024 * 1024));
                }
            } catch (e) {
                while (true) {}
            }
        )JS");
        CHECK_FALSE(res.ok);
        CHECK(res.stats.out_of_memory);
    }

    SUBCASE("Infinite recursion hits JS stack limit safely") {
        const auto res = rt.eval_script("function f(){ return f(); } f();");
        CHECK_FALSE(res.ok);
        CHECK(res.return_value_or_error.find("stack") != std::string::npos);
    }

    SUBCASE("Zero OS / std / filesystem / network APIs exposed") {
        const auto res = rt.eval_script("typeof os === 'undefined' && typeof std === 'undefined' && typeof fetch === 'undefined'");
        REQUIRE(res.ok);
        CHECK(res.return_value_or_error == "true");
    }
}

TEST_CASE("DOM Proxy mutates XanaduDocument safely with generational handles and triggers revision bumps") {
    const std::filesystem::path fixture = std::filesystem::path(XANADU_FIXTURES_DIR) / "interactive_dom.html";
    std::ifstream ifs(fixture, std::ios::binary);
    REQUIRE(ifs.good());
    const std::string html((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());

    auto store = std::make_shared<core::BufferStore>();
    auto uri = net::parse_uri("https://example.org/interactive.html").value();
    auto ingested = ingest::ingest_html(uri, html, store);
    REQUIRE(ingested.is_ok());

    auto& doc = *ingested.value().document;
    auto db = core::LinkStore::open(":memory:").value();

    js::JsSandboxContext rt;
    rt.bind_document(&doc, &db);

    // Run extracted inline script (registers click listener on #heading)
    REQUIRE(ingested.value().inline_scripts.size() == 1);
    auto init_res = rt.eval_script(ingested.value().inline_scripts[0]);
    REQUIRE(init_res.ok);

    // Dispatch click on #heading -> listener updates .banner textContent to "Clicked!"
    const auto heading_id = doc.annotations().find_by_dom_id("heading");
    REQUIRE(heading_id.has_value());
    const std::uint64_t rev_before = doc.revision();
    auto click_res = rt.dispatch_event(*heading_id, "click");
    REQUIRE(click_res.ok);
    CHECK(click_res.dom_mutated);
    CHECK(doc.revision() > rev_before);
    REQUIRE(click_res.console_logs.size() == 1);
    CHECK(click_res.console_logs[0] == "handled:click");

    const auto status_id = doc.annotations().find_by_dom_id("status");
    REQUIRE(status_id.has_value());
    CHECK(doc.text_slice(doc.annotations().get(*status_id)->range).value() == "Clicked!");

    // Generational handle safety: hold JS reference to #child, then overwrite #container.textContent
    auto stale_res = rt.eval_script(R"JS(
        const child = document.getElementById("child");
        const container = document.getElementById("container");
        container.textContent = "Replaced";
        // Accessing tombstoned child must return null, NEVER crash / UAF
        child.textContent === null;
    )JS");
    REQUIRE(stale_res.ok);
    CHECK(stale_res.return_value_or_error == "true");
    CHECK(stale_res.dom_mutated);

    // Unbind document before destroying JS runtime: accessing old refs must remain safe
    rt.unbind_document();
    auto after_unbind = rt.eval_script("document.getElementById('heading') === null");
    REQUIRE(after_unbind.ok);
    CHECK(after_unbind.return_value_or_error == "true");
}

TEST_CASE("window.xanadu extension API: getBacklinks, transclude, and annotate") {
    auto store = std::make_shared<core::BufferStore>();
    auto db = core::LinkStore::open(":memory:").value();

    auto origin = core::XanaduDocument::create_immutable_snapshot(
        "https://example.org/origin", "Origin", core::DocumentOriginKind::WebHtml,
        "Hello Xanadu Transclusion", store).value();

    auto note = core::XanaduDocument::create_mutable_note("xanadu://notes/js-api", "JS Note", store);
    REQUIRE(note->insert_utf8(0, "Prefix: ").is_ok());

    // Add an incoming backlink targeting note
    REQUIRE(db.put_link(
        core::SpanRef{origin->id(), 0, 5},
        core::SpanRef{note->id(), 0, 6},
        core::LinkType::Hyperlink).is_ok());

    js::JsSandboxContext rt;
    rt.bind_document(note.get(), &db);

    const std::string script =
        "const bl = window.xanadu.getBacklinks();"
        "const ok1 = window.xanadu.transclude({ docId: '" + origin->id().value + "', offset: 6, length: 6 });"
        "const ok2 = window.xanadu.annotate(0, 6, 'js-tag');"
        "bl.length + ':' + ok1 + ':' + ok2;";

    const auto res = rt.eval_script(script);
    REQUIRE(res.ok);
    CHECK(res.return_value_or_error == "1:true:true");
    CHECK(res.dom_mutated);
    CHECK(res.links_mutated);
    CHECK(note->text_all() == "Prefix: Xanadu");
    CHECK(note->annotations().live_count() == 1);
    CHECK(db.get_backlinks(origin->id()).value().size() == 1);

    SUBCASE("Unimplemented DOM API exception is logged non-fatally and never blocks Xanadu") {
        const auto bad = rt.eval_script("document.createElement('div');");
        CHECK_FALSE(bad.ok);
        CHECK(!bad.return_value_or_error.empty());

        // Subsequent Xanadu API calls continue working normally
        const auto ok_after = rt.eval_script("window.xanadu.getBacklinks().length;");
        REQUIRE(ok_after.ok);
        CHECK(ok_after.return_value_or_error == "1");
    }
}

TEST_CASE("JsSandboxContext quantizes Date.now, new Date, and performance.now in privacy mode") {
    js::SandboxConfig cfg;
    cfg.timer_granularity_ms = 100;
    js::JsSandboxContext rt(cfg);

    const auto res = rt.eval_script(R"JS(
        let allQuantized = true;
        for (let i = 0; i < 20; ++i) {
            const dNow = Date.now();
            const dObj = new Date().getTime();
            const dCtorNow = new Date(0).constructor.now();
            const pNow = performance.now();
            if ((dNow % 100) !== 0 || (dObj % 100) !== 0 || (dCtorNow % 100) !== 0 || (pNow % 100) !== 0) {
                allQuantized = false;
                break;
            }
        }
        const explicitDate = new Date(1700000000123).getTime();
        const ctorLocked = (new Date(0).constructor === Date) && (Date.prototype.constructor === Date);
        const protoSafe = (typeof Object.getPrototypeOf(Date).now === 'undefined');
        const instanceofOk = (new Date() instanceof Date);
        allQuantized && ctorLocked && protoSafe && instanceofOk &&
            (explicitDate === 1700000000123) && (performance.timeOrigin % 100 === 0);
    )JS");
    REQUIRE(res.ok);
    CHECK(res.return_value_or_error == "true");
}
