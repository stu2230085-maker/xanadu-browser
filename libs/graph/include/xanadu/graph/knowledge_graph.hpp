#pragma once

#include <xanadu/core/link_store.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace xanadu::graph {

enum class NodeOrigin : std::uint8_t {
    Web = 0,
    Gopher = 1,
    Gemini = 2,
    Onion = 3,
    XanaduNote = 4,
    LocalFile = 5,
    Unknown = 6
};

struct GraphNode {
    std::string canonical_uri;
    std::string label;
    NodeOrigin origin{NodeOrigin::Unknown};

    float x{0.0f};
    float y{0.0f};
    float vx{0.0f};
    float vy{0.0f};
    float radius{10.0f};

    std::uint32_t in_degree{0};
    std::uint32_t out_degree{0};
    std::uint32_t transclusion_degree{0};
    std::uint32_t cluster_id{0};
    bool pinned{false};
};

struct GraphEdge {
    std::size_t source_idx{0};
    std::size_t target_idx{0};
    core::LinkType type{core::LinkType::Hyperlink};
    std::uint32_t weight{1};
};

struct ForceLayoutConfig {
    float repulsion_k{6400.0f};
    float spring_k{0.045f};
    float rest_length{110.0f};
    float gravity_k{0.018f};
    float damping{0.82f};
    float max_step_delta{28.0f};
    float dt{1.0f};
};

struct GraphBounds {
    float min_x{0.0f};
    float min_y{0.0f};
    float max_x{0.0f};
    float max_y{0.0f};

    [[nodiscard]] float width() const noexcept { return max_x - min_x; }
    [[nodiscard]] float height() const noexcept { return max_y - min_y; }
    [[nodiscard]] float center_x() const noexcept { return 0.5f * (min_x + max_x); }
    [[nodiscard]] float center_y() const noexcept { return 0.5f * (min_y + max_y); }
};

// Strips snapshot hash suffixes ("#fnv:...", "#sha256:...") so multiple snapshots of the same
// URI coalesce into a single canonical graph node.
[[nodiscard]] std::string normalize_graph_uri(std::string_view raw_doc_id_or_uri);
[[nodiscard]] NodeOrigin classify_uri_origin(std::string_view canonical_uri) noexcept;
[[nodiscard]] std::string make_short_label(std::string_view canonical_uri);

// 100% Headless force-directed knowledge graph built from LinkStore (WWW, Gopher, Gemini, .onion, xanadu://).
class KnowledgeGraph {
public:
    static KnowledgeGraph build_from_link_store(
        const core::LinkStore& store,
        std::size_t max_nodes = 512,
        std::size_t max_links = 4096);

    void clear() noexcept;

    // Inserts or returns existing node index; returns std::nullopt if max_nodes cap is exceeded.
    std::optional<std::size_t> add_node(
        std::string_view raw_uri,
        std::string_view custom_label = {},
        std::size_t max_nodes = 512);

    // Adds or increments weight of a directed edge between two normalized URIs (ignores self-loops).
    bool add_edge(
        std::string_view source_raw_uri,
        std::string_view target_raw_uri,
        core::LinkType type,
        std::size_t max_nodes = 512);

    // Recomputes node radii from degrees and places unpinned nodes on a deterministic spiral/ring.
    void init_deterministic_layout(std::uint64_t seed = 0x58414E414455ULL);

    // Advances one force-directed iteration and returns total kinetic energy (sum of v^2).
    float step(const ForceLayoutConfig& cfg = {});

    // Runs up to max_iterations until kinetic energy falls below stop_energy; returns final energy.
    float solve(
        int max_iterations = 120,
        float stop_energy = 0.05f,
        const ForceLayoutConfig& cfg = {});

    // Assigns deterministic connected-component cluster_id values (0..K-1) and returns K.
    std::uint32_t compute_clusters();

    // Computes an undirected shortest path of node indices from source_idx to target_idx (empty if unreachable).
    [[nodiscard]] std::vector<std::size_t> shortest_path(
        std::size_t source_idx,
        std::size_t target_idx) const;

    [[nodiscard]] std::optional<std::size_t> find_node(std::string_view raw_uri) const;
    [[nodiscard]] std::optional<std::size_t> hit_test(
        float world_x, float world_y, float padding = 6.0f) const noexcept;
    [[nodiscard]] std::vector<std::size_t> neighbors_of(std::size_t node_idx) const;
    [[nodiscard]] GraphBounds compute_bounds() const noexcept;

    [[nodiscard]] const std::vector<GraphNode>& nodes() const noexcept { return nodes_; }
    [[nodiscard]] std::vector<GraphNode>& nodes_mut() noexcept { return nodes_; }
    [[nodiscard]] const std::vector<GraphEdge>& edges() const noexcept { return edges_; }

    [[nodiscard]] bool empty() const noexcept { return nodes_.empty(); }
    [[nodiscard]] std::size_t node_count() const noexcept { return nodes_.size(); }
    [[nodiscard]] std::size_t edge_count() const noexcept { return edges_.size(); }
    [[nodiscard]] float last_energy() const noexcept { return last_energy_; }

private:
    void update_node_radii() noexcept;

    std::vector<GraphNode> nodes_;
    std::vector<GraphEdge> edges_;
    std::unordered_map<std::string, std::size_t> uri_to_idx_;
    std::unordered_map<std::uint64_t, std::size_t> edge_key_to_idx_;
    float last_energy_{0.0f};
};

} // namespace xanadu::graph
