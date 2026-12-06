#include <xanadu/exporter/document_exporter.hpp>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <memory>
#include <unordered_set>

namespace xanadu::exporter {

namespace {

std::string strip_snapshot_suffix(std::string_view raw) {
    if (const auto pos = raw.find("#fnv:"); pos != std::string_view::npos) {
        raw = raw.substr(0, pos);
    } else if (const auto sha = raw.find("#sha256:"); sha != std::string_view::npos) {
        raw = raw.substr(0, sha);
    }
    return std::string(raw);
}

std::string escape_yaml_quoted(std::string_view sv) {
    std::string out;
    out.reserve(sv.size() + 4);
    for (char c : sv) {
        if (c == '"' || c == '\\') {
            out.push_back('\\');
            out.push_back(c);
        } else if (c == '\n' || c == '\r') {
            out.push_back(' ');
        } else {
            out.push_back(c);
        }
    }
    return out;
}

std::string escape_html(std::string_view sv) {
    std::string out;
    out.reserve(sv.size() + 16);
    for (char c : sv) {
        switch (c) {
            case '&':  out += "&amp;"; break;
            case '<':  out += "&lt;"; break;
            case '>':  out += "&gt;"; break;
            case '"':  out += "&quot;"; break;
            case '\'': out += "&#39;"; break;
            default:   out.push_back(c); break;
        }
    }
    return out;
}

std::vector<std::string> collect_unique_transclusion_origins(const core::XanaduDocument& doc) {
    std::vector<std::string> origins;
    std::unordered_set<std::string> seen;
    for (const auto& p : doc.piece_table().pieces()) {
        if (p.source != core::BufferSource::ExternalTransclusion || p.byte_length == 0) {
            continue;
        }
        std::string uri = strip_snapshot_suffix(p.origin_doc_id.value);
        if (seen.insert(uri).second) {
            origins.push_back(std::move(uri));
        }
    }
    return origins;
}

void append_markdown_blockquote(std::string& out, std::string_view text) {
    std::size_t pos = 0;
    while (pos < text.size()) {
        const auto nl = text.find('\n', pos);
        const std::string_view line = (nl == std::string_view::npos)
            ? text.substr(pos)
            : text.substr(pos, nl - pos);
        out += "> ";
        out.append(line);
        out.push_back('\n');
        if (nl == std::string_view::npos) {
            break;
        }
        pos = nl + 1;
    }
}

} // namespace

std::string slug_for_uri(std::string_view raw_uri) {
    std::string base = strip_snapshot_suffix(raw_uri);
    if (const auto sep = base.find("://"); sep != std::string::npos) {
        base = base.substr(sep + 3);
    }

    std::string out;
    out.reserve(std::min<std::size_t>(base.size(), 96));
    bool prev_dash = false;
    for (char ch : base) {
        const auto uc = static_cast<unsigned char>(ch);
        if (std::isalnum(uc) != 0 || ch == '_' || ch == '-') {
            out.push_back(static_cast<char>(std::tolower(uc)));
            prev_dash = false;
        } else if (!out.empty() && !prev_dash) {
            out.push_back('-');
            prev_dash = true;
        }
        if (out.size() >= 96) {
            break;
        }
    }
    while (!out.empty() && out.back() == '-') {
        out.pop_back();
    }
    if (out.empty()) {
        return "untitled";
    }
    return out;
}

std::string export_to_obsidian_markdown(
    const core::XanaduDocument& doc,
    const ExportOptions& opts) {

    const auto origins = collect_unique_transclusion_origins(doc);
    std::string out;
    out.reserve(doc.byte_length() + 512);

    if (opts.include_frontmatter) {
        out += "---\n";
        out += "title: \"" + escape_yaml_quoted(doc.title()) + "\"\n";
        out += "uri: \"" + escape_yaml_quoted(doc.canonical_uri()) + "\"\n";
        out += "doc_id: \"" + escape_yaml_quoted(doc.id().value) + "\"\n";
        out += "mutable: " + std::string(doc.is_mutable() ? "true" : "false") + "\n";
        if (!origins.empty()) {
            out += "transclusion_sources:\n";
            for (const auto& src : origins) {
                out += "  - \"" + escape_yaml_quoted(src) + "\"\n";
            }
        }
        out += "---\n\n";
    }

    std::uint32_t cursor = 0;
    const auto& pt = doc.piece_table();
    for (const auto& p : pt.pieces()) {
        if (p.byte_length == 0) continue;
        auto slice_res = pt.materialize_slice(core::LogicalRange{cursor, cursor + p.byte_length});
        cursor += p.byte_length;
        if (slice_res.is_err()) continue;

        const std::string& chunk = slice_res.value();
        if (p.source == core::BufferSource::ExternalTransclusion) {
            const std::string origin_uri = strip_snapshot_suffix(p.origin_doc_id.value);
            const std::string slug = slug_for_uri(origin_uri);
            if (!out.empty() && out.back() != '\n') {
                out.push_back('\n');
            }
            out += "> [!quote] Transclusion from [[" + slug + "]]\n";
            append_markdown_blockquote(out, chunk);
            out += "> <!-- xanadu-origin: " + p.origin_doc_id.value +
                   " [" + std::to_string(p.byte_offset) + ".." +
                   std::to_string(p.byte_offset + p.byte_length) + "] -->\n\n";
        } else {
            out.append(chunk);
        }
    }

    if (opts.include_provenance_footer && !origins.empty()) {
        if (!out.empty() && out.back() != '\n') {
            out.push_back('\n');
        }
        out += "\n## Transclusion Sources\n\n";
        for (const auto& src : origins) {
            out += "- [[" + slug_for_uri(src) + "]] — " + src + "\n";
        }
    }

    return out;
}

std::string export_to_standalone_html(
    const core::XanaduDocument& doc,
    const ExportOptions& opts) {

    const auto origins = collect_unique_transclusion_origins(doc);
    std::string out;
    out.reserve(doc.byte_length() + 1024);

    out += "<!DOCTYPE html>\n<html lang=\"en\">\n<head>\n<meta charset=\"utf-8\">\n";
    out += "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n";
    out += "<title>" + escape_html(doc.title()) + "</title>\n";
    out += "<style>\n"
           "body{background:#0d1117;color:#e6edf3;font-family:system-ui,-apple-system,sans-serif;"
           "line-height:1.65;max-width:820px;margin:2rem auto;padding:0 1.25rem;}\n"
           "header{border-bottom:1px solid #30363d;margin-bottom:1.5rem;padding-bottom:.75rem;}\n"
           "header .meta{color:#8b949e;font-size:.875rem;word-break:break-all;}\n"
           ".xanadu-body{white-space:pre-wrap;}\n"
           "blockquote.xanadu-transclusion{margin:1rem 0;padding:.75rem 1rem;"
           "border-left:4px solid #58a6ff;background:#161b22;border-radius:4px;}\n"
           "blockquote.xanadu-transclusion footer{color:#8b949e;font-size:.8rem;margin-top:.4rem;}\n"
           ".provenance{margin-top:2rem;border-top:1px solid #30363d;padding-top:1rem;color:#8b949e;}\n"
           "</style>\n</head>\n<body>\n";

    out += "<header>\n<h1>" + escape_html(doc.title()) + "</h1>\n";
    out += "<div class=\"meta\">" + escape_html(doc.canonical_uri()) + "</div>\n</header>\n";
    out += "<main class=\"xanadu-body\">\n";

    std::uint32_t cursor = 0;
    const auto& pt = doc.piece_table();
    for (const auto& p : pt.pieces()) {
        if (p.byte_length == 0) continue;
        auto slice_res = pt.materialize_slice(core::LogicalRange{cursor, cursor + p.byte_length});
        cursor += p.byte_length;
        if (slice_res.is_err()) continue;

        const std::string escaped = escape_html(slice_res.value());
        if (p.source == core::BufferSource::ExternalTransclusion) {
            const std::string origin_uri = strip_snapshot_suffix(p.origin_doc_id.value);
            out += "<blockquote class=\"xanadu-transclusion\" data-origin=\"" +
                   escape_html(p.origin_doc_id.value) + "\" data-range=\"" +
                   std::to_string(p.byte_offset) + ".." +
                   std::to_string(p.byte_offset + p.byte_length) + "\">";
            out += escaped;
            out += "<footer>Transcluded from " + escape_html(origin_uri) + "</footer></blockquote>\n";
        } else {
            out += "<span>" + escaped + "</span>";
        }
    }

    out += "\n</main>\n";

    if (opts.include_provenance_footer && !origins.empty()) {
        out += "<section class=\"provenance\">\n<h2>Transclusion Sources</h2>\n<ul>\n";
        for (const auto& src : origins) {
            out += "<li>" + escape_html(src) + "</li>\n";
        }
        out += "</ul>\n</section>\n";
    }

    out += "</body>\n</html>\n";
    return out;
}

Result<BatchExportStats, core::CoreError> export_all_notes_to_directory(
    const core::LinkStore& store,
    const std::filesystem::path& output_dir,
    ExportFormat format,
    const ExportOptions& opts) {

    auto notes_res = store.list_xanadu_documents();
    if (notes_res.is_err()) {
        return make_err(notes_res.error());
    }

    std::error_code ec;
    std::filesystem::create_directories(output_dir, ec);
    if (ec) {
        return make_err(core::CoreError::DatabaseError);
    }

    auto buf_store = std::make_shared<core::BufferStore>();
    BatchExportStats stats;
    const std::string ext = (format == ExportFormat::ObsidianMarkdown) ? ".md" : ".html";
    std::unordered_set<std::string> used_names;

    for (const auto& uri : notes_res.value()) {
        auto doc_res = store.load_xanadu_document(uri, buf_store);
        if (doc_res.is_err()) {
            ++stats.failed_count;
            continue;
        }

        std::string base_slug = slug_for_uri(uri);
        std::string candidate = base_slug;
        std::size_t suffix = 2;
        while (!used_names.insert(candidate).second) {
            candidate = base_slug + "-" + std::to_string(suffix++);
        }

        const std::filesystem::path file_path = output_dir / (candidate + ext);
        const std::string rendered = (format == ExportFormat::ObsidianMarkdown)
            ? export_to_obsidian_markdown(*doc_res.value(), opts)
            : export_to_standalone_html(*doc_res.value(), opts);

        std::ofstream ofs(file_path, std::ios::binary | std::ios::trunc);
        if (!ofs) {
            ++stats.failed_count;
            continue;
        }
        ofs.write(rendered.data(), static_cast<std::streamsize>(rendered.size()));
        if (!ofs.good()) {
            ++stats.failed_count;
            continue;
        }
        ++stats.exported_count;
        stats.written_files.push_back(file_path);
    }

    return stats;
}

} // namespace xanadu::exporter
