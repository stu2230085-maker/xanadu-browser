#pragma once

#include <xanadu/core/buffer_store.hpp>
#include <xanadu/core/document.hpp>
#include <xanadu/core/link_store.hpp>
#include <xanadu/foundation/result.hpp>
#include <xanadu/search/search_index.hpp>
#include <xanadu/versioning/snapshot_store.hpp>

#include <filesystem>
#include <functional>
#include <iosfwd>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace xanadu::mcp {

enum class McpError : std::uint8_t {
    DatabaseOpenFailed
};

// Local JSON-RPC 2.0 / Model Context Protocol (MCP) server exposing structured Xanadu spans,
// FTS5 search, bidirectional backlinks, knowledge graph, and zero-copy transclusion note creation.
// Supports both newline-delimited JSON-RPC and Content-Length framed stdio transports.
class McpServer {
public:
    using ActiveDocumentProvider = std::function<const core::XanaduDocument*()>;

    static Result<McpServer, McpError> open(const std::filesystem::path& db_path);

    McpServer(
        std::shared_ptr<core::BufferStore> buffer_store,
        core::LinkStore* link_store,
        search::SearchIndex* search_index,
        versioning::SnapshotStore* snapshot_store);

    ~McpServer();
    McpServer(McpServer&&) noexcept;
    McpServer& operator=(McpServer&&) noexcept;

    McpServer(const McpServer&) = delete;
    McpServer& operator=(const McpServer&) = delete;

    void set_active_document_provider(ActiveDocumentProvider provider);

    // Processes one JSON-RPC 2.0 request. Returns std::nullopt for JSON-RPC notifications (no "id").
    [[nodiscard]] std::optional<std::string> handle_json_rpc(std::string_view raw_json);

    // Reads JSON-RPC frames from `in` until EOF and writes responses to `out`.
    void run_stdio(std::istream& in, std::ostream& out);

private:
    struct Impl;
    explicit McpServer(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

} // namespace xanadu::mcp
