#pragma once

#include <xanadu/core/document.hpp>
#include <xanadu/core/link_store.hpp>
#include <xanadu/foundation/result.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace xanadu::exporter {

enum class ExportFormat : std::uint8_t {
    ObsidianMarkdown = 0,
    StandaloneHtml = 1
};

struct ExportOptions {
    bool include_frontmatter{true};
    bool include_provenance_footer{true};
};

struct BatchExportStats {
    std::size_t exported_count{0};
    std::size_t failed_count{0};
    std::vector<std::filesystem::path> written_files;
};

// Converts any canonical URI or snapshot DocumentId into a safe, portable filename/wikilink slug.
[[nodiscard]] std::string slug_for_uri(std::string_view raw_uri);

// Exports a XanaduDocument to Obsidian-compatible Markdown with YAML frontmatter,
// wikilinked transclusion callouts, and an origin provenance table.
[[nodiscard]] std::string export_to_obsidian_markdown(
    const core::XanaduDocument& doc,
    const ExportOptions& opts = {});

// Exports a XanaduDocument to a zero-dependency standalone HTML5 document with dark theme CSS
// and provenance-annotated transclusion blocks.
[[nodiscard]] std::string export_to_standalone_html(
    const core::XanaduDocument& doc,
    const ExportOptions& opts = {});

// Batch-exports all local xanadu:// notes stored in LinkStore to output_dir.
[[nodiscard]] Result<BatchExportStats, core::CoreError> export_all_notes_to_directory(
    const core::LinkStore& store,
    const std::filesystem::path& output_dir,
    ExportFormat format = ExportFormat::ObsidianMarkdown,
    const ExportOptions& opts = {});

} // namespace xanadu::exporter
