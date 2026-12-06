#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <xanadu/core/buffer_store.hpp>
#include <xanadu/core/document.hpp>
#include <xanadu/core/link_store.hpp>
#include <xanadu/exporter/document_exporter.hpp>

#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>

using namespace xanadu;
using namespace xanadu::exporter;

TEST_CASE("slug_for_uri normalizes URIs into safe portable slugs") {
    CHECK(slug_for_uri("xanadu://notes/research_1") == "notes-research_1");
    CHECK(slug_for_uri("https://example.org/a/b?x=1#fnv:0123456789abcdef") == "example-org-a-b-x-1");
    CHECK(slug_for_uri("///") == "untitled");
}

TEST_CASE("export_to_obsidian_markdown and export_to_standalone_html preserve transclusion provenance") {
    auto store = std::make_shared<core::BufferStore>();
    auto src = core::XanaduDocument::create_immutable_snapshot(
        "https://example.org/xanadu-origin",
        "Origin <Doc>",
        core::DocumentOriginKind::WebHtml,
        "Project Xanadu enables <zero-copy> transclusion.",
        store).value();

    auto note = core::XanaduDocument::create_mutable_note(
        "xanadu://notes/synthesis", "My Synthesis Note", store);
    REQUIRE(note->insert_utf8(0, "Summary:\n").is_ok());

    const std::string full = src->text_all();
    const auto pos = static_cast<std::uint32_t>(full.find("<zero-copy>"));
    REQUIRE(pos != std::string::npos);
    REQUIRE(note->transclude(note->byte_length(), core::SpanRef{src->id(), pos, 24}).is_ok());

    const std::string md = export_to_obsidian_markdown(*note);
    CHECK(md.find("title: \"My Synthesis Note\"") != std::string::npos);
    CHECK(md.find("[[example-org-xanadu-origin]]") != std::string::npos);
    CHECK(md.find("<zero-copy> transclusion") != std::string::npos);
    CHECK(md.find("## Transclusion Sources") != std::string::npos);

    const std::string html = export_to_standalone_html(*note);
    CHECK(html.find("<!DOCTYPE html>") == 0);
    CHECK(html.find("blockquote class=\"xanadu-transclusion\"") != std::string::npos);
    CHECK(html.find("&lt;zero-copy&gt; transclusion") != std::string::npos);
    CHECK(html.find("https://example.org/xanadu-origin") != std::string::npos);
}

TEST_CASE("export_all_notes_to_directory batch-exports persisted xanadu:// notes") {
    const auto out_dir = std::filesystem::temp_directory_path() / "xanadu_test_export_batch";
    std::error_code ec;
    std::filesystem::remove_all(out_dir, ec);

    auto db = core::LinkStore::open(":memory:").value();
    auto store = std::make_shared<core::BufferStore>();

    auto n1 = core::XanaduDocument::create_mutable_note("xanadu://notes/alpha", "Alpha", store);
    REQUIRE(n1->insert_utf8(0, "Alpha body").is_ok());
    REQUIRE(db.save_xanadu_document(*n1).is_ok());

    auto n2 = core::XanaduDocument::create_mutable_note("xanadu://notes/beta", "Beta", store);
    REQUIRE(n2->insert_utf8(0, "Beta body").is_ok());
    REQUIRE(db.save_xanadu_document(*n2).is_ok());

    const auto md_res = export_all_notes_to_directory(db, out_dir, ExportFormat::ObsidianMarkdown);
    REQUIRE(md_res.is_ok());
    CHECK(md_res.value().exported_count == 2);
    CHECK(md_res.value().failed_count == 0);
    REQUIRE(md_res.value().written_files.size() == 2);

    std::ifstream ifs(md_res.value().written_files[0]);
    std::ostringstream oss;
    oss << ifs.rdbuf();
    CHECK(oss.str().find("title:") != std::string::npos);

    std::filesystem::remove_all(out_dir, ec);
}
