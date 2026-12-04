#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <xanadu/net/async_fetch_pool.hpp>
#include <xanadu/net/fetcher.hpp>
#include <xanadu/net/uri.hpp>

#include <cstdlib>
#include <filesystem>
#include <string>
#include <unordered_set>

using namespace xanadu::net;

namespace {

std::string fixture_file_uri(std::string_view filename) {
    std::filesystem::path p = std::filesystem::path(XANADU_FIXTURES_DIR) / filename;
    std::string generic = p.generic_string();
    if (!generic.empty() && generic.front() == '/') {
        return "file://" + generic;
    }
    return "file:///" + generic;
}

} // namespace

TEST_CASE("URI parsing: HTTPS, HTTP, Gopher, Gophers, File, Xanadu") {
    SUBCASE("HTTPS default port omission and host lowercasing") {
        auto res = parse_uri("HTTPS://Example.COM:443/a/b/../c?x=1#sec");
        REQUIRE(res.is_ok());
        const auto& u = res.value();
        CHECK(u.scheme == Scheme::Https);
        CHECK(u.host == "example.com");
        CHECK(u.port == 443);
        CHECK(u.path == "/a/c");
        CHECK(u.query == "x=1");
        CHECK(u.fragment == "sec");
        CHECK(u.canonical_str(false) == "https://example.com/a/c?x=1");
        CHECK(u.canonical_str(true) == "https://example.com/a/c?x=1#sec");
    }

    SUBCASE("Gopher default port 70 and item-type extraction") {
        auto root = parse_uri("gopher://gopher.floodgap.com/");
        REQUIRE(root.is_ok());
        CHECK(root.value().scheme == Scheme::Gopher);
        CHECK(root.value().port == 70);
        CHECK(root.value().gopher_type == GopherItemKind::SubMenu);
        CHECK(root.value().gopher_selector.empty());

        auto txt = parse_uri("gopher://gopher.floodgap.com:70/0/gopher/relevance.txt");
        REQUIRE(txt.is_ok());
        CHECK(txt.value().gopher_type == GopherItemKind::TextFile);
        CHECK(txt.value().gopher_selector == "/gopher/relevance.txt");
        CHECK(txt.value().canonical_str() == "gopher://gopher.floodgap.com/0/gopher/relevance.txt");

        auto custom_port = parse_uri("gophers://hole.example.org:7070/1/menu");
        REQUIRE(custom_port.is_ok());
        CHECK(custom_port.value().scheme == Scheme::Gophers);
        CHECK(custom_port.value().port == 7070);
        CHECK(custom_port.value().gopher_type == GopherItemKind::SubMenu);
        CHECK(custom_port.value().gopher_selector == "/menu");
        CHECK(custom_port.value().canonical_str() == "gophers://hole.example.org:7070/1/menu");
    }

    SUBCASE("File URI POSIX and Windows drive-letter forms") {
        auto posix = parse_uri("file:///home/user/doc%20name.html");
        REQUIRE(posix.is_ok());
        CHECK(posix.value().scheme == Scheme::File);
        CHECK(posix.value().file_path_utf8() == "/home/user/doc name.html");

        auto win = parse_uri("file:///C:/Users/demo/test.html");
        REQUIRE(win.is_ok());
        CHECK(win.value().file_path_utf8() == "C:/Users/demo/test.html");
    }

    SUBCASE("Xanadu local synthesis note URI") {
        auto x = parse_uri("xanadu://notes/research-1");
        REQUIRE(x.is_ok());
        CHECK(x.value().scheme == Scheme::Xanadu);
        CHECK(x.value().host == "notes");
        CHECK(x.value().path == "/research-1");
        CHECK(x.value().canonical_str() == "xanadu://notes/research-1");
    }

    SUBCASE("Invalid URIs fail cleanly") {
        CHECK(parse_uri("").error() == UriError::Empty);
        CHECK(parse_uri("ftp://example.com/file").error() == UriError::UnsupportedScheme);
        CHECK(parse_uri("javascript:alert(1)").error() == UriError::UnsupportedScheme);
        CHECK(parse_uri("/relative/path").error() == UriError::RelativeWithoutBase);
        CHECK(parse_uri("https://example.com:99999/").error() == UriError::InvalidPort);
        CHECK(parse_uri("https:///missing-host").error() == UriError::MalformedAuthority);
    }
}

TEST_CASE("URI relative resolution") {
    auto base = parse_uri("https://en.wikipedia.org/wiki/Project_Xanadu").value();

    auto r1 = resolve_uri(base, "/wiki/Transclusion");
    REQUIRE(r1.is_ok());
    CHECK(r1.value().canonical_str() == "https://en.wikipedia.org/wiki/Transclusion");

    auto r2 = resolve_uri(base, "../about/index.html?lang=ja#top");
    REQUIRE(r2.is_ok());
    CHECK(r2.value().canonical_str(true) == "https://en.wikipedia.org/about/index.html?lang=ja#top");

    auto r3 = resolve_uri(base, "//commons.wikimedia.org/wiki/Main_Page");
    REQUIRE(r3.is_ok());
    CHECK(r3.value().canonical_str() == "https://commons.wikimedia.org/wiki/Main_Page");

    auto r4 = resolve_uri(base, "#History");
    REQUIRE(r4.is_ok());
    CHECK(r4.value().canonical_str(true) == "https://en.wikipedia.org/wiki/Project_Xanadu#History");
}

TEST_CASE("Fetcher offline file:// fixtures, size caps, binary rejection, and cancellation") {
    CurlGlobalGuard guard;
    Fetcher fetcher;

    SUBCASE("Load UTF-8 HTML fixture") {
        auto uri = parse_uri(fixture_file_uri("hello.html")).value();
        auto res = fetcher.fetch(uri);
        REQUIRE(res.is_ok());
        CHECK(res.value().status_code == 200);
        CHECK(res.value().mime_type == "text/html");
        CHECK(res.value().is_valid_utf8);
        std::string body(res.value().raw_bytes.begin(), res.value().raw_bytes.end());
        CHECK(body.find("こんにちは Xanadu") != std::string::npos);
    }

    SUBCASE("Load Gophermap fixture") {
        auto uri = parse_uri(fixture_file_uri("sample.gophermap")).value();
        auto res = fetcher.fetch(uri);
        REQUIRE(res.is_ok());
        CHECK(res.value().mime_type == "text/gopher-menu");
        CHECK(res.value().is_valid_utf8);
    }

    SUBCASE("Enforce max_body_bytes cap") {
        auto uri = parse_uri(fixture_file_uri("hello.html")).value();
        FetchOptions tiny_opts;
        tiny_opts.max_body_bytes = 16;
        auto res = fetcher.fetch(uri, {}, tiny_opts);
        REQUIRE(res.is_err());
        CHECK(res.error().kind == NetErrorKind::ResponseTooLarge);
    }

    SUBCASE("Reject binary content safely") {
        auto uri = parse_uri(fixture_file_uri("sample_binary.bin")).value();
        auto res = fetcher.fetch(uri);
        REQUIRE(res.is_err());
        CHECK(res.error().kind == NetErrorKind::UnsupportedBinaryContent);
    }

    SUBCASE("Pre-cancelled stop_token returns Cancelled immediately") {
        std::stop_source ss;
        ss.request_stop();
        auto uri = parse_uri(fixture_file_uri("hello.html")).value();
        auto res = fetcher.fetch(uri, ss.get_token());
        REQUIRE(res.is_err());
        CHECK(res.error().kind == NetErrorKind::Cancelled);
    }

    SUBCASE("Custom local xanadu:// loader hook") {
        fetcher.set_xanadu_loader([](const ParsedUri& u) -> xanadu::Result<FetchResponse, NetError> {
            FetchResponse r;
            r.final_uri = u;
            r.mime_type = "text/xanadu";
            const std::string text = "Local synthesis note";
            r.raw_bytes.assign(text.begin(), text.end());
            r.is_valid_utf8 = true;
            return r;
        });
        auto uri = parse_uri("xanadu://notes/demo").value();
        auto res = fetcher.fetch(uri);
        REQUIRE(res.is_ok());
        CHECK(res.value().mime_type == "text/xanadu");
    }
}

TEST_CASE("AsyncFetchPool processes concurrent offline jobs cleanly") {
    CurlGlobalGuard guard;
    AsyncFetchPool pool(2);

    auto u1 = parse_uri(fixture_file_uri("hello.html")).value();
    auto u2 = parse_uri(fixture_file_uri("sample.gophermap")).value();

    pool.enqueue(FetchRequest{1, 10, u1, {}, std::nullopt});
    pool.enqueue(FetchRequest{2, 11, u2, {}, std::nullopt});

    std::unordered_set<std::uint64_t> seen_ids;
    while (seen_ids.size() < 2) {
        auto batch = pool.wait_and_drain();
        for (const auto& item : batch) {
            REQUIRE(item.result.is_ok());
            seen_ids.insert(item.request_id);
        }
    }
    CHECK(seen_ids.contains(1));
    CHECK(seen_ids.contains(2));
}

TEST_CASE("Opt-in live smoke tests (set XANADU_RUN_LIVE_TESTS=1 to enable)") {
    const char* flag = std::getenv("XANADU_RUN_LIVE_TESTS");
    if (flag == nullptr || std::string_view(flag) != "1") {
        return;
    }

    CurlGlobalGuard guard;
    Fetcher fetcher;

    SUBCASE("Live HTTPS fetch") {
        auto uri = parse_uri("https://example.com/").value();
        auto res = fetcher.fetch(uri);
        REQUIRE(res.is_ok());
        CHECK(res.value().status_code == 200);
        CHECK(!res.value().raw_bytes.empty());
    }

    SUBCASE("Live Gopher fetch") {
        auto uri = parse_uri("gopher://gopher.floodgap.com/").value();
        auto res = fetcher.fetch(uri);
        REQUIRE(res.is_ok());
        CHECK(res.value().mime_type == "text/gopher-menu");
        CHECK(!res.value().raw_bytes.empty());
    }
}
