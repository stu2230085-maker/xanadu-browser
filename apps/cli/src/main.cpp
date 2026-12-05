#include <xanadu/core/buffer_store.hpp>
#include <xanadu/core/link_store.hpp>
#include <xanadu/graph/knowledge_graph.hpp>
#include <xanadu/mcp/mcp_server.hpp>
#include <xanadu/net/fetcher.hpp>
#include <xanadu/net/uri.hpp>
#include <xanadu/privacy/privacy_manager.hpp>
#include <xanadu/search/search_index.hpp>
#include <xanadu/versioning/diff_engine.hpp>
#include <xanadu/versioning/snapshot_store.hpp>

#include <algorithm>
#include <iostream>
#include <memory>
#include <numeric>
#include <string>
#include <string_view>
#include <vector>

namespace {

void print_usage() {
    std::cerr << "Usage:\n"
              << "  xanadu-cli [--tor <socks5h://host:port>] [--tor-only] [--no-tracker-block] <uri>\n"
              << "  xanadu-cli search <db_path> <query>\n"
              << "  xanadu-cli diff <db_path> <canonical_uri>\n"
              << "  xanadu-cli graph <db_path>\n"
              << "  xanadu-cli mcp [db_path]\n";
}

int run_search_subcommand(int argc, char** argv) {
    if (argc < 4) {
        print_usage();
        return 1;
    }
    const std::string db_path = argv[2];
    std::string query;
    for (int i = 3; i < argc; ++i) {
        if (i > 3) query.push_back(' ');
        query += argv[i];
    }

    auto idx_res = xanadu::search::SearchIndex::open(db_path);
    if (idx_res.is_err()) {
        std::cerr << "Failed to open search database: " << db_path << "\n";
        return 2;
    }
    auto hits_res = idx_res.value().search(xanadu::search::SearchQuery{query, 0xFFFFFFFFU, 32});
    if (hits_res.is_err()) {
        std::cerr << "Search query failed.\n";
        return 3;
    }
    const auto& hits = hits_res.value();
    std::cout << "Hits: " << hits.size() << "\n";
    for (const auto& h : hits) {
        std::cout << "- " << h.canonical_uri
                  << " [" << h.matched_span.byte_offset << ".." << h.matched_span.end_offset() << "]"
                  << " | " << h.title << "\n";
        if (!h.snippet_utf8.empty()) {
            std::cout << "  " << h.snippet_utf8 << "\n";
        }
    }
    return 0;
}

const char* diff_kind_name(xanadu::versioning::DiffKind k) noexcept {
    switch (k) {
        case xanadu::versioning::DiffKind::Unchanged: return "UNCHANGED";
        case xanadu::versioning::DiffKind::Moved:     return "MOVED";
        case xanadu::versioning::DiffKind::Modified:  return "MODIFIED";
        case xanadu::versioning::DiffKind::Deleted:   return "DELETED";
        case xanadu::versioning::DiffKind::Inserted:  return "INSERTED";
    }
    return "UNKNOWN";
}

int run_diff_subcommand(int argc, char** argv) {
    if (argc < 4) {
        print_usage();
        return 1;
    }
    const std::string db_path = argv[2];
    const std::string uri = argv[3];

    auto store_res = xanadu::versioning::SnapshotStore::open(db_path);
    if (store_res.is_err()) {
        std::cerr << "Failed to open snapshot database: " << db_path << "\n";
        return 2;
    }
    auto list_res = store_res.value().list_snapshots(uri, 2);
    if (list_res.is_err() || list_res.value().size() < 2) {
        std::cerr << "Need at least 2 snapshots for URI: " << uri << "\n";
        return 3;
    }

    auto buf = std::make_shared<xanadu::core::BufferStore>();
    const auto& newer_meta = list_res.value()[0];
    const auto& older_meta = list_res.value()[1];
    auto old_doc = store_res.value().load_snapshot(older_meta.snapshot_id, buf);
    auto new_doc = store_res.value().load_snapshot(newer_meta.snapshot_id, buf);
    if (old_doc.is_err() || new_doc.is_err()) {
        std::cerr << "Failed to load snapshots for diff.\n";
        return 4;
    }

    const auto diff = xanadu::versioning::compute_document_diff(*old_doc.value(), *new_doc.value());
    std::cout << "Diff " << uri << " (#" << older_meta.snapshot_id << " -> #" << newer_meta.snapshot_id << ")\n"
              << "Summary: unchanged=" << diff.unchanged_count
              << " moved=" << diff.moved_count
              << " modified=" << diff.modified_count
              << " deleted=" << diff.deleted_count
              << " inserted=" << diff.inserted_count << "\n";
    for (const auto& link : diff.links) {
        if (link.kind == xanadu::versioning::DiffKind::Unchanged) continue;
        std::cout << "  [" << diff_kind_name(link.kind) << "]";
        if (link.old_span.has_value()) {
            std::cout << " old=" << link.old_span->byte_offset << ".." << link.old_span->end_offset();
        }
        if (link.new_span.has_value()) {
            std::cout << " new=" << link.new_span->byte_offset << ".." << link.new_span->end_offset();
        }
        std::cout << " (sim=" << link.similarity << ")\n";
    }
    return 0;
}

int run_graph_subcommand(int argc, char** argv) {
    if (argc < 3) {
        print_usage();
        return 1;
    }
    const std::string db_path = argv[2];
    auto db_res = xanadu::core::LinkStore::open(db_path);
    if (db_res.is_err()) {
        std::cerr << "Failed to open link database: " << db_path << "\n";
        return 2;
    }

    auto g = xanadu::graph::KnowledgeGraph::build_from_link_store(db_res.value());
    (void)g.solve(120, 0.05f);

    std::cout << "Knowledge Graph (" << db_path << ")\n"
              << "Nodes: " << g.node_count() << " | Edges: " << g.edge_count() << "\n";

    std::vector<std::size_t> order(g.node_count());
    std::iota(order.begin(), order.end(), 0);
    std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        const auto da = g.nodes()[a].in_degree + g.nodes()[a].out_degree;
        const auto db = g.nodes()[b].in_degree + g.nodes()[b].out_degree;
        if (da != db) return da > db;
        return g.nodes()[a].canonical_uri < g.nodes()[b].canonical_uri;
    });

    const std::size_t shown = std::min<std::size_t>(order.size(), 20);
    for (std::size_t i = 0; i < shown; ++i) {
        const auto& n = g.nodes()[order[i]];
        std::cout << "  - " << n.canonical_uri
                  << " (in=" << n.in_degree
                  << ", out=" << n.out_degree
                  << ", trans=" << n.transclusion_degree << ")\n";
    }
    return 0;
}

int run_mcp_subcommand(int argc, char** argv) {
    const std::string db_path = (argc >= 3) ? std::string(argv[2]) : std::string("xanadu_links.sqlite3");
    auto srv_res = xanadu::mcp::McpServer::open(db_path);
    if (srv_res.is_err()) {
        std::cerr << "Failed to open Xanadu database for MCP server: " << db_path << "\n";
        return 2;
    }
    srv_res.value().run_stdio(std::cin, std::cout);
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        print_usage();
        return 1;
    }

    if (std::string_view(argv[1]) == "search") {
        return run_search_subcommand(argc, argv);
    }
    if (std::string_view(argv[1]) == "diff") {
        return run_diff_subcommand(argc, argv);
    }
    if (std::string_view(argv[1]) == "graph") {
        return run_graph_subcommand(argc, argv);
    }
    if (std::string_view(argv[1]) == "mcp") {
        return run_mcp_subcommand(argc, argv);
    }

    xanadu::privacy::TorPolicyConfig policy_cfg;
    policy_cfg.mode = xanadu::privacy::RoutingMode::AutoOnion;
    bool tracker_blocking = true;
    std::string target_uri;

    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--tor" && i + 1 < argc) {
            const auto ep = xanadu::privacy::Socks5hEndpoint::parse(argv[++i]);
            if (ep.is_err()) {
                std::cerr << "Error: --tor requires a valid socks5h://host:port endpoint (plain socks5:// is rejected to prevent DNS leaks).\n";
                return 2;
            }
            policy_cfg.tor_proxy = ep.value();
        } else if (arg == "--tor-only") {
            policy_cfg.mode = xanadu::privacy::RoutingMode::TorOnly;
        } else if (arg == "--no-tracker-block") {
            tracker_blocking = false;
        } else if (arg == "-h" || arg == "--help") {
            print_usage();
            return 0;
        } else if (!arg.empty() && arg[0] == '-') {
            std::cerr << "Unknown option: " << arg << "\n";
            print_usage();
            return 1;
        } else {
            target_uri = std::string(arg);
        }
    }

    if (target_uri.empty()) {
        print_usage();
        return 1;
    }

    xanadu::net::CurlGlobalGuard curl_guard;

    auto parsed = xanadu::net::parse_uri(target_uri);
    if (parsed.is_err()) {
        std::cerr << "Invalid URI: " << target_uri << "\n";
        return 2;
    }

    auto privacy_mgr = std::make_shared<xanadu::privacy::PrivacyManager>(
        policy_cfg, xanadu::privacy::TorControlConfig{}, tracker_blocking);
    privacy_mgr->set_tracker_blocking_enabled(tracker_blocking);

    xanadu::net::Fetcher fetcher(xanadu::net::FetchOptions{}, privacy_mgr);
    auto res = fetcher.fetch(parsed.value());
    if (res.is_err()) {
        std::cerr << "Fetch failed: " << res.error().message
                  << " (code=" << res.error().os_or_curl_code << ")\n";
        return 3;
    }

    const auto& resp = res.value();
    std::cout << "Final URI: " << resp.final_uri.canonical_str() << "\n"
              << "Status:    " << resp.status_code << "\n"
              << "MIME:      " << resp.mime_type << "\n"
              << "Charset:   " << (resp.header_charset.empty() ? "(none)" : resp.header_charset) << "\n"
              << "Bytes:     " << resp.raw_bytes.size() << "\n"
              << "UTF-8 OK:  " << (resp.is_valid_utf8 ? "true" : "false") << "\n"
              << "Via Tor:   " << (resp.routed_via_tor ? "true" : "false")
              << " (epoch=" << resp.tor_isolation_epoch << ")\n";
    return 0;
}
