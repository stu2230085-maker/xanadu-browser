#include <xanadu/mcp/mcp_server.hpp>
#include <xanadu/mcp/mini_json.hpp>

#include <xanadu/graph/knowledge_graph.hpp>

#include <algorithm>
#include <cctype>
#include <iostream>
#include <limits>
#include <vector>

namespace xanadu::mcp {

namespace {

std::string to_lower_ascii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

const char* link_type_name(core::LinkType t) noexcept {
    switch (t) {
        case core::LinkType::Hyperlink:    return "hyperlink";
        case core::LinkType::Transclusion: return "transclusion";
        case core::LinkType::UserSpanLink: return "user_span_link";
    }
    return "hyperlink";
}

const char* annotation_kind_name(core::AnnotationKind k) noexcept {
    switch (k) {
        case core::AnnotationKind::Heading:        return "heading";
        case core::AnnotationKind::Paragraph:      return "paragraph";
        case core::AnnotationKind::Preformatted:   return "preformatted";
        case core::AnnotationKind::Blockquote:     return "blockquote";
        case core::AnnotationKind::List:           return "list";
        case core::AnnotationKind::ListItem:       return "list_item";
        case core::AnnotationKind::HorizontalRule: return "hr";
        case core::AnnotationKind::Container:      return "container";
        case core::AnnotationKind::Link:           return "link";
        case core::AnnotationKind::Strong:         return "strong";
        case core::AnnotationKind::Emphasis:       return "emphasis";
        case core::AnnotationKind::InlineCode:     return "inline_code";
        case core::AnnotationKind::UserHighlight:  return "user_highlight";
        case core::AnnotationKind::UserNote:       return "user_note";
        case core::AnnotationKind::LinkAnchor:     return "link_anchor";
        case core::AnnotationKind::Table:          return "table";
        case core::AnnotationKind::TableRow:       return "table_row";
        case core::AnnotationKind::TableCell:      return "table_cell";
        case core::AnnotationKind::MathInline:     return "math_inline";
        case core::AnnotationKind::MathBlock:      return "math_block";
        case core::AnnotationKind::Image:          return "image";
    }
    return "unknown";
}

const char* node_origin_name(graph::NodeOrigin o) noexcept {
    switch (o) {
        case graph::NodeOrigin::Web:        return "web";
        case graph::NodeOrigin::Gopher:     return "gopher";
        case graph::NodeOrigin::Gemini:     return "gemini";
        case graph::NodeOrigin::Onion:      return "onion";
        case graph::NodeOrigin::XanaduNote: return "xanadu_note";
        case graph::NodeOrigin::LocalFile:  return "local_file";
        case graph::NodeOrigin::Unknown:    return "unknown";
    }
    return "unknown";
}

JsonValue make_rpc_result(const JsonValue& id, JsonValue result) {
    return JsonValue::make_object({
        {"jsonrpc", "2.0"},
        {"id", id},
        {"result", std::move(result)}
    });
}

JsonValue make_rpc_error(const JsonValue& id, int code, std::string message) {
    return JsonValue::make_object({
        {"jsonrpc", "2.0"},
        {"id", id},
        {"error", JsonValue::make_object({
            {"code", code},
            {"message", std::move(message)}
        })}
    });
}

JsonValue make_tool_response(const JsonValue& payload, bool is_error = false) {
    JsonArray content;
    content.push_back(JsonValue::make_object({
        {"type", "text"},
        {"text", payload.dump()}
    }));
    return JsonValue::make_object({
        {"content", std::move(content)},
        {"isError", is_error}
    });
}

JsonValue serialize_document_spans(const core::XanaduDocument& doc) {
    JsonArray pieces;
    std::uint32_t cursor = 0;
    for (const auto& p : doc.piece_table().pieces()) {
        const char* src_kind = "original";
        if (p.source == core::BufferSource::LocalAppend) src_kind = "local_append";
        else if (p.source == core::BufferSource::ExternalTransclusion) src_kind = "transclusion";
        pieces.push_back(JsonValue::make_object({
            {"source", src_kind},
            {"logicalStart", cursor},
            {"logicalEnd", cursor + p.byte_length},
            {"originDocId", p.origin_doc_id.value},
            {"originOffset", p.byte_offset},
            {"byteLength", p.byte_length}
        }));
        cursor += p.byte_length;
    }

    JsonArray annotations;
    for (const auto* ann : doc.annotations().all_live()) {
        if (ann == nullptr || ann->hidden) continue;
        JsonObject entry = {
            {"kind", annotation_kind_name(ann->kind)},
            {"startByte", ann->range.start_byte},
            {"endByte", ann->range.end_byte},
            {"tag", ann->tag_name}
        };
        if (!ann->href.empty()) entry.emplace_back("href", ann->href);
        if (!ann->dom_id.empty()) entry.emplace_back("domId", ann->dom_id);
        if (!ann->marker_or_note.empty()) entry.emplace_back("note", ann->marker_or_note);
        annotations.push_back(JsonValue::make_object(std::move(entry)));
    }

    return JsonValue::make_object({
        {"docId", doc.id().value},
        {"canonicalUri", doc.canonical_uri()},
        {"title", doc.title()},
        {"mutable", doc.is_mutable()},
        {"byteLength", doc.byte_length()},
        {"textUtf8", doc.text_all()},
        {"pieces", std::move(pieces)},
        {"annotations", std::move(annotations)}
    });
}

JsonValue build_tools_list() {
    JsonArray tools;

    tools.push_back(JsonValue::make_object({
        {"name", "get_active_document_spans"},
        {"description", "Return clean UTF-8 text, PieceTable transclusion origins, and standoff annotations for the active document or a specified URI/xanadu:// note."},
        {"inputSchema", JsonValue::make_object({
            {"type", "object"},
            {"properties", JsonValue::make_object({
                {"uri", JsonValue::make_object({
                    {"type", "string"},
                    {"description", "Optional canonical URI (e.g. xanadu://notes/scratchpad or snapshot URI). Omit to read the active document."}
                })}
            })}
        })}
    }));

    tools.push_back(JsonValue::make_object({
        {"name", "search_fts5"},
        {"description", "Search indexed WWW, Gopher, Gemini, and xanadu:// notes using SQLite FTS5 trigram + short-CJK fallback, returning exact UTF-8 SpanRefs."},
        {"inputSchema", JsonValue::make_object({
            {"type", "object"},
            {"properties", JsonValue::make_object({
                {"query", JsonValue::make_object({{"type", "string"}, {"description", "Search query (Japanese or English)"}})},
                {"limit", JsonValue::make_object({{"type", "integer"}, {"description", "Max results (default 16)"}})}
            })},
            {"required", JsonValue::make_array({"query"})}
        })}
    }));

    tools.push_back(JsonValue::make_object({
        {"name", "get_backlinks"},
        {"description", "Return all bidirectional incoming links and rectangular image transclusions referencing a target document ID."},
        {"inputSchema", JsonValue::make_object({
            {"type", "object"},
            {"properties", JsonValue::make_object({
                {"doc_id", JsonValue::make_object({{"type", "string"}, {"description", "Target DocumentId (canonical URI or snapshot doc_id)"}})}
            })},
            {"required", JsonValue::make_array({"doc_id"})}
        })}
    }));

    tools.push_back(JsonValue::make_object({
        {"name", "list_notes"},
        {"description", "List all saved local xanadu:// synthesis notes."},
        {"inputSchema", JsonValue::make_object({
            {"type", "object"},
            {"properties", JsonValue::make_object({})}
        })}
    }));

    tools.push_back(JsonValue::make_object({
        {"name", "create_transclusion_note"},
        {"description", "Create or overwrite a local xanadu:// synthesis note with live zero-copy PieceTable transclusions pointing back to source SpanRefs."},
        {"inputSchema", JsonValue::make_object({
            {"type", "object"},
            {"properties", JsonValue::make_object({
                {"uri", JsonValue::make_object({{"type", "string"}, {"description", "Target xanadu://notes/<slug> URI"}})},
                {"title", JsonValue::make_object({{"type", "string"}, {"description", "Note title"}})},
                {"intro_text", JsonValue::make_object({{"type", "string"}, {"description", "Optional summary/heading text prepended before transcluded spans"}})},
                {"spans", JsonValue::make_object({
                    {"type", "array"},
                    {"description", "Array of source SpanRef objects { doc_id, offset, length, label? } to transclude"},
                    {"items", JsonValue::make_object({
                        {"type", "object"},
                        {"properties", JsonValue::make_object({
                            {"doc_id", JsonValue::make_object({{"type", "string"}})},
                            {"offset", JsonValue::make_object({{"type", "integer"}})},
                            {"length", JsonValue::make_object({{"type", "integer"}})},
                            {"label", JsonValue::make_object({{"type", "string"}})}
                        })},
                        {"required", JsonValue::make_array({"doc_id", "offset", "length"})}
                    })}
                })}
            })},
            {"required", JsonValue::make_array({"uri", "title"})}
        })}
    }));

    tools.push_back(JsonValue::make_object({
        {"name", "get_knowledge_graph"},
        {"description", "Build and return nodes, edges, and degrees of the unified multi-protocol Knowledge Graph."},
        {"inputSchema", JsonValue::make_object({
            {"type", "object"},
            {"properties", JsonValue::make_object({
                {"max_nodes", JsonValue::make_object({{"type", "integer"}, {"description", "Max graph nodes (default 256)"}})}
            })}
        })}
    }));

    return JsonValue::make_object({{"tools", std::move(tools)}});
}

} // namespace

struct McpServer::Impl {
    std::shared_ptr<core::BufferStore> buffer_store;
    std::unique_ptr<core::LinkStore> owned_link_store;
    std::unique_ptr<search::SearchIndex> owned_search_index;
    std::unique_ptr<versioning::SnapshotStore> owned_snapshot_store;

    core::LinkStore* link_store{nullptr};
    search::SearchIndex* search_index{nullptr};
    versioning::SnapshotStore* snapshot_store{nullptr};
    ActiveDocumentProvider active_doc_provider;

    bool ensure_origin_buffer_hydrated(const core::DocumentId& doc_id) {
        if (!buffer_store) return false;
        if (buffer_store->contains(doc_id)) return true;
        if (snapshot_store == nullptr) return false;

        const std::string base_uri = graph::normalize_graph_uri(doc_id.value);
        auto snaps = snapshot_store->list_snapshots(base_uri, 32);
        if (snaps.is_err()) return false;
        for (const auto& meta : snaps.value()) {
            if (meta.doc_id == doc_id || doc_id.value == base_uri) {
                auto loaded = snapshot_store->load_snapshot(meta.snapshot_id, buffer_store);
                if (loaded.is_ok()) {
                    if (loaded.value()->id() != doc_id) {
                        (void)buffer_store->register_immutable(doc_id, loaded.value()->text_all());
                    }
                    return buffer_store->contains(doc_id);
                }
            }
        }
        return false;
    }

    JsonValue call_tool(std::string_view name, const JsonValue& args) {
        if (name == "get_active_document_spans") {
            const JsonValue* uri_v = args.find("uri");
            const std::string_view uri = (uri_v != nullptr) ? uri_v->as_string() : std::string_view{};

            if (uri.empty()) {
                if (active_doc_provider) {
                    if (const auto* active = active_doc_provider(); active != nullptr) {
                        return make_tool_response(serialize_document_spans(*active), false);
                    }
                }
                return make_tool_response(JsonValue::make_object({{"error", "No active document bound; pass a 'uri' parameter"}}), true);
            }

            if (uri.starts_with("xanadu://") && link_store != nullptr) {
                auto loaded = link_store->load_xanadu_document(uri, buffer_store);
                if (loaded.is_ok()) {
                    return make_tool_response(serialize_document_spans(*loaded.value()), false);
                }
            }
            if (snapshot_store != nullptr) {
                const std::string base_uri = graph::normalize_graph_uri(uri);
                auto snaps = snapshot_store->list_snapshots(base_uri, 8);
                if (snaps.is_ok() && !snaps.value().empty()) {
                    std::int64_t chosen_id = snaps.value().front().snapshot_id;
                    for (const auto& s : snaps.value()) {
                        if (s.doc_id.value == uri) {
                            chosen_id = s.snapshot_id;
                            break;
                        }
                    }
                    auto loaded = snapshot_store->load_snapshot(chosen_id, buffer_store);
                    if (loaded.is_ok()) {
                        return make_tool_response(serialize_document_spans(*loaded.value()), false);
                    }
                }
            }
            return make_tool_response(JsonValue::make_object({{"error", "Document not found for URI: " + std::string(uri)}}), true);
        }

        if (name == "search_fts5") {
            if (search_index == nullptr) {
                return make_tool_response(JsonValue::make_object({{"error", "SearchIndex unavailable"}}), true);
            }
            const JsonValue* qv = args.find("query");
            if (qv == nullptr || !qv->is_string() || qv->as_string().empty()) {
                return make_tool_response(JsonValue::make_object({{"error", "Missing required 'query' string"}}), true);
            }
            const JsonValue* lv = args.find("limit");
            const std::int64_t raw_lim = (lv != nullptr && lv->is_number()) ? lv->as_int64(16) : 16;
            const std::size_t limit = static_cast<std::size_t>(std::clamp<std::int64_t>(raw_lim, 1, 100));

            auto res = search_index->search(search::SearchQuery{std::string(qv->as_string()), 0xFFFFFFFFU, limit});
            if (res.is_err()) {
                return make_tool_response(JsonValue::make_object({{"error", "Search query failed"}}), true);
            }

            JsonArray hits;
            for (const auto& h : res.value()) {
                hits.push_back(JsonValue::make_object({
                    {"docId", h.matched_span.doc_id.value},
                    {"canonicalUri", h.canonical_uri},
                    {"title", h.title},
                    {"byteOffset", h.matched_span.byte_offset},
                    {"byteLength", h.matched_span.byte_length},
                    {"snippet", h.snippet_utf8},
                    {"score", h.score}
                }));
            }
            return make_tool_response(JsonValue::make_object({
                {"query", std::string(qv->as_string())},
                {"hits", std::move(hits)}
            }), false);
        }

        if (name == "get_backlinks") {
            if (link_store == nullptr) {
                return make_tool_response(JsonValue::make_object({{"error", "LinkStore unavailable"}}), true);
            }
            const JsonValue* dv = args.find("doc_id");
            if (dv == nullptr || !dv->is_string() || dv->as_string().empty()) {
                return make_tool_response(JsonValue::make_object({{"error", "Missing required 'doc_id' string"}}), true);
            }
            const core::DocumentId target_id{std::string(dv->as_string())};

            JsonArray links;
            if (auto bl = link_store->get_backlinks(target_id); bl.is_ok()) {
                for (const auto& r : bl.value()) {
                    links.push_back(JsonValue::make_object({
                        {"linkId", r.link_id},
                        {"type", link_type_name(r.type)},
                        {"sourceDocId", r.source.doc_id.value},
                        {"sourceOffset", r.source.byte_offset},
                        {"sourceLength", r.source.byte_length},
                        {"targetOffset", r.target.byte_offset},
                        {"targetLength", r.target.byte_length}
                    }));
                }
            }

            JsonArray img_links;
            if (auto ibl = link_store->get_image_backlinks(target_id); ibl.is_ok()) {
                for (const auto& r : ibl.value()) {
                    img_links.push_back(JsonValue::make_object({
                        {"linkId", r.link_id},
                        {"sourceDocId", r.source_doc_id.value},
                        {"imageUri", r.target_image.image_uri},
                        {"cropX", static_cast<double>(r.target_image.crop.x)},
                        {"cropY", static_cast<double>(r.target_image.crop.y)},
                        {"cropW", static_cast<double>(r.target_image.crop.w)},
                        {"cropH", static_cast<double>(r.target_image.crop.h)}
                    }));
                }
            }

            return make_tool_response(JsonValue::make_object({
                {"docId", target_id.value},
                {"backlinks", std::move(links)},
                {"imageBacklinks", std::move(img_links)}
            }), false);
        }

        if (name == "list_notes") {
            if (link_store == nullptr) {
                return make_tool_response(JsonValue::make_object({{"error", "LinkStore unavailable"}}), true);
            }
            auto notes = link_store->list_xanadu_documents();
            if (notes.is_err()) {
                return make_tool_response(JsonValue::make_object({{"error", "Failed to list notes"}}), true);
            }
            JsonArray arr;
            for (const auto& uri : notes.value()) {
                arr.push_back(JsonValue(uri));
            }
            return make_tool_response(JsonValue::make_object({{"notes", std::move(arr)}}), false);
        }

        if (name == "create_transclusion_note") {
            if (link_store == nullptr || !buffer_store) {
                return make_tool_response(JsonValue::make_object({{"error", "LinkStore/BufferStore unavailable"}}), true);
            }
            const JsonValue* uv = args.find("uri");
            const JsonValue* tv = args.find("title");
            if (uv == nullptr || !uv->is_string() || tv == nullptr || !tv->is_string()) {
                return make_tool_response(JsonValue::make_object({{"error", "Missing required 'uri' or 'title'"}}), true);
            }
            const std::string uri(uv->as_string());
            if (!uri.starts_with("xanadu://")) {
                return make_tool_response(JsonValue::make_object({{"error", "Target URI must use xanadu:// scheme"}}), true);
            }

            auto note = core::XanaduDocument::create_mutable_note(uri, std::string(tv->as_string()), buffer_store);
            if (const JsonValue* iv = args.find("intro_text"); iv != nullptr && iv->is_string() && !iv->as_string().empty()) {
                std::string intro(iv->as_string());
                if (intro.back() != '\n') intro.push_back('\n');
                intro.push_back('\n');
                if (note->insert_utf8(0, intro).is_err()) {
                    return make_tool_response(JsonValue::make_object({{"error", "Invalid UTF-8 in intro_text"}}), true);
                }
            }

            std::size_t transcluded_count = 0;
            JsonArray skipped;
            if (const JsonValue* sv = args.find("spans"); sv != nullptr) {
                if (const auto* arr = sv->as_array(); arr != nullptr) {
                    for (const auto& item : *arr) {
                        const JsonValue* dv = item.find("doc_id");
                        const JsonValue* ov = item.find("offset");
                        const JsonValue* lv = item.find("length");
                        if (dv == nullptr || ov == nullptr || lv == nullptr ||
                            !dv->is_string() || !ov->is_number() || !lv->is_number()) {
                            continue;
                        }
                        const core::DocumentId src_id{std::string(dv->as_string())};
                        const std::int64_t off_i = ov->as_int64(-1);
                        const std::int64_t len_i = lv->as_int64(0);
                        if (off_i < 0 || len_i <= 0) {
                            skipped.push_back(JsonValue(src_id.value));
                            continue;
                        }

                        if (!ensure_origin_buffer_hydrated(src_id)) {
                            skipped.push_back(JsonValue(src_id.value));
                            continue;
                        }

                        if (const JsonValue* lbl = item.find("label"); lbl != nullptr && lbl->is_string() && !lbl->as_string().empty()) {
                            (void)note->insert_utf8(note->byte_length(), std::string(lbl->as_string()) + "\n");
                        }

                        const core::SpanRef foreign{
                            src_id,
                            static_cast<std::uint32_t>(off_i),
                            static_cast<std::uint32_t>(len_i)
                        };
                        if (note->transclude(note->byte_length(), foreign).is_ok()) {
                            ++transcluded_count;
                            (void)note->insert_utf8(note->byte_length(), "\n\n");
                        } else {
                            skipped.push_back(JsonValue(src_id.value));
                        }
                    }
                }
            }

            if (link_store->save_xanadu_document(*note).is_err()) {
                return make_tool_response(JsonValue::make_object({{"error", "Failed to save xanadu:// note"}}), true);
            }
            if (search_index != nullptr) {
                privacy::DocumentPrivacyContext ctx;
                ctx.canonical_uri = uri;
                ctx.host = "notes";
                (void)search_index->index_document(*note, ctx);
            }

            return make_tool_response(JsonValue::make_object({
                {"uri", uri},
                {"title", note->title()},
                {"byteLength", note->byte_length()},
                {"transcludedSpans", transcluded_count},
                {"skippedSpans", std::move(skipped)}
            }), false);
        }

        if (name == "get_knowledge_graph") {
            if (link_store == nullptr) {
                return make_tool_response(JsonValue::make_object({{"error", "LinkStore unavailable"}}), true);
            }
            const JsonValue* mv = args.find("max_nodes");
            const std::int64_t raw_max = (mv != nullptr && mv->is_number()) ? mv->as_int64(256) : 256;
            const std::size_t max_nodes = static_cast<std::size_t>(std::clamp<std::int64_t>(raw_max, 1, 1024));

            auto g = graph::KnowledgeGraph::build_from_link_store(*link_store, max_nodes);
            (void)g.solve(80, 0.05f);

            JsonArray nodes;
            for (const auto& n : g.nodes()) {
                nodes.push_back(JsonValue::make_object({
                    {"uri", n.canonical_uri},
                    {"label", n.label},
                    {"origin", node_origin_name(n.origin)},
                    {"inDegree", n.in_degree},
                    {"outDegree", n.out_degree},
                    {"transclusionDegree", n.transclusion_degree}
                }));
            }
            JsonArray edges;
            for (const auto& e : g.edges()) {
                if (e.source_idx >= g.node_count() || e.target_idx >= g.node_count()) continue;
                edges.push_back(JsonValue::make_object({
                    {"source", g.nodes()[e.source_idx].canonical_uri},
                    {"target", g.nodes()[e.target_idx].canonical_uri},
                    {"type", link_type_name(e.type)},
                    {"weight", e.weight}
                }));
            }
            return make_tool_response(JsonValue::make_object({
                {"nodeCount", g.node_count()},
                {"edgeCount", g.edge_count()},
                {"nodes", std::move(nodes)},
                {"edges", std::move(edges)}
            }), false);
        }

        return make_tool_response(JsonValue::make_object({{"error", "Unknown tool: " + std::string(name)}}), true);
    }
};

McpServer::McpServer(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
McpServer::~McpServer() = default;
McpServer::McpServer(McpServer&&) noexcept = default;
McpServer& McpServer::operator=(McpServer&&) noexcept = default;

Result<McpServer, McpError> McpServer::open(const std::filesystem::path& db_path) {
    auto impl = std::make_unique<Impl>();
    impl->buffer_store = std::make_shared<core::BufferStore>();

    auto ls = core::LinkStore::open(db_path);
    auto si = search::SearchIndex::open(db_path);
    auto ss = versioning::SnapshotStore::open(db_path);
    if (ls.is_err() || si.is_err() || ss.is_err()) {
        return make_err(McpError::DatabaseOpenFailed);
    }

    impl->owned_link_store = std::make_unique<core::LinkStore>(std::move(ls.value()));
    impl->owned_search_index = std::make_unique<search::SearchIndex>(std::move(si.value()));
    impl->owned_snapshot_store = std::make_unique<versioning::SnapshotStore>(std::move(ss.value()));

    impl->link_store = impl->owned_link_store.get();
    impl->search_index = impl->owned_search_index.get();
    impl->snapshot_store = impl->owned_snapshot_store.get();
    return McpServer(std::move(impl));
}

McpServer::McpServer(
    std::shared_ptr<core::BufferStore> buffer_store,
    core::LinkStore* link_store,
    search::SearchIndex* search_index,
    versioning::SnapshotStore* snapshot_store)
    : impl_(std::make_unique<Impl>()) {
    impl_->buffer_store = buffer_store ? std::move(buffer_store) : std::make_shared<core::BufferStore>();
    impl_->link_store = link_store;
    impl_->search_index = search_index;
    impl_->snapshot_store = snapshot_store;
}

void McpServer::set_active_document_provider(ActiveDocumentProvider provider) {
    if (impl_) {
        impl_->active_doc_provider = std::move(provider);
    }
}

std::optional<std::string> McpServer::handle_json_rpc(std::string_view raw_json) {
    auto parsed = parse_json(raw_json);
    if (parsed.is_err() || !parsed.value().is_object()) {
        return make_rpc_error(JsonValue(nullptr), -32700, "Parse error").dump();
    }

    const auto& req = parsed.value();
    const JsonValue* id_ptr = req.find("id");
    const bool is_notification = (id_ptr == nullptr);
    const JsonValue id = is_notification ? JsonValue(nullptr) : *id_ptr;

    const JsonValue* method_ptr = req.find("method");
    if (method_ptr == nullptr || !method_ptr->is_string()) {
        if (is_notification) return std::nullopt;
        return make_rpc_error(id, -32600, "Invalid Request: missing method").dump();
    }

    const std::string_view method = method_ptr->as_string();
    if (method == "notifications/initialized" || method.starts_with("notifications/")) {
        return std::nullopt;
    }

    if (method == "initialize") {
        JsonValue res = JsonValue::make_object({
            {"protocolVersion", "2024-11-05"},
            {"capabilities", JsonValue::make_object({
                {"tools", JsonValue::make_object({})}
            })},
            {"serverInfo", JsonValue::make_object({
                {"name", "xanadu-browser"},
                {"version", "0.2.0"}
            })}
        });
        return make_rpc_result(id, std::move(res)).dump();
    }

    if (method == "ping") {
        return make_rpc_result(id, JsonValue::make_object({})).dump();
    }

    if (method == "tools/list") {
        return make_rpc_result(id, build_tools_list()).dump();
    }

    if (method == "tools/call") {
        const JsonValue* params = req.find("params");
        if (params == nullptr || !params->is_object()) {
            return make_rpc_error(id, -32602, "Invalid params").dump();
        }
        const JsonValue* tool_name = params->find("name");
        if (tool_name == nullptr || !tool_name->is_string()) {
            return make_rpc_error(id, -32602, "Invalid params: missing tool name").dump();
        }
        const JsonValue empty_args = JsonValue::make_object({});
        const JsonValue* args = params->find("arguments");
        const JsonValue& effective_args = (args != nullptr && args->is_object()) ? *args : empty_args;

        JsonValue result = impl_->call_tool(tool_name->as_string(), effective_args);
        return make_rpc_result(id, std::move(result)).dump();
    }

    if (is_notification) {
        return std::nullopt;
    }
    return make_rpc_error(id, -32601, "Method not found: " + std::string(method)).dump();
}

void McpServer::run_stdio(std::istream& in, std::ostream& out) {
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.empty()) {
            continue;
        }

        // Auto-detect Content-Length framed transport vs newline-delimited JSON-RPC
        const std::string low = to_lower_ascii(line);
        if (low.starts_with("content-length:")) {
            const std::size_t content_len = static_cast<std::size_t>(
                std::strtoull(line.c_str() + 15, nullptr, 10));
            // Consume remaining headers up to blank line
            while (std::getline(in, line)) {
                if (!line.empty() && line.back() == '\r') line.pop_back();
                if (line.empty()) break;
            }
            if (content_len == 0 || content_len > (16U * 1024U * 1024U)) {
                continue;
            }
            std::string body(content_len, '\0');
            in.read(body.data(), static_cast<std::streamsize>(content_len));
            if (static_cast<std::size_t>(in.gcount()) != content_len) {
                break;
            }
            if (auto resp = handle_json_rpc(body); resp.has_value()) {
                out << "Content-Length: " << resp->size() << "\r\n\r\n" << *resp << std::flush;
            }
        } else {
            if (auto resp = handle_json_rpc(line); resp.has_value()) {
                out << *resp << "\n" << std::flush;
            }
        }
    }
}

} // namespace xanadu::mcp
