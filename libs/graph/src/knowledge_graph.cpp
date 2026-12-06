#include <xanadu/graph/knowledge_graph.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <queue>
#include <utility>

namespace xanadu::graph {

namespace {

constexpr float kTwoPi = 6.28318530717958647692f;

std::string to_lower_ascii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

std::string_view trim_ascii(std::string_view sv) noexcept {
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front())) != 0) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back())) != 0) {
        sv.remove_suffix(1);
    }
    return sv;
}

std::uint64_t splitmix64(std::uint64_t& state) noexcept {
    state += 0x9E3779B97F4A7C15ULL;
    std::uint64_t z = state;
    z = (z ^ (z >> 30U)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27U)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31U);
}

std::uint64_t make_edge_key(std::size_t src, std::size_t dst, core::LinkType type) noexcept {
    const auto s = static_cast<std::uint64_t>(src) & 0xFFFFFFFULL;
    const auto d = static_cast<std::uint64_t>(dst) & 0xFFFFFFFULL;
    const auto t = static_cast<std::uint64_t>(type) & 0xFFULL;
    return (s << 36U) | (d << 8U) | t;
}

std::string_view extract_host(std::string_view canonical_uri) noexcept {
    const auto sep = canonical_uri.find("://");
    if (sep == std::string_view::npos) {
        return {};
    }
    std::string_view rest = canonical_uri.substr(sep + 3);
    const auto slash = rest.find('/');
    if (slash != std::string_view::npos) {
        rest = rest.substr(0, slash);
    }
    const auto q = rest.find('?');
    if (q != std::string_view::npos) {
        rest = rest.substr(0, q);
    }
    if (!rest.empty() && rest.front() == '[') {
        const auto close = rest.find(']');
        if (close != std::string_view::npos) {
            return rest.substr(0, close + 1);
        }
    } else if (const auto colon = rest.rfind(':'); colon != std::string_view::npos) {
        rest = rest.substr(0, colon);
    }
    return rest;
}

} // namespace

std::string normalize_graph_uri(std::string_view raw_doc_id_or_uri) {
    std::string_view sv = trim_ascii(raw_doc_id_or_uri);
    if (sv.empty()) {
        return {};
    }
    if (const auto fnv = sv.find("#fnv:"); fnv != std::string_view::npos) {
        sv = sv.substr(0, fnv);
    } else if (const auto sha = sv.find("#sha256:"); sha != std::string_view::npos) {
        sv = sv.substr(0, sha);
    }
    return std::string(sv);
}

NodeOrigin classify_uri_origin(std::string_view canonical_uri) noexcept {
    const auto sep = canonical_uri.find("://");
    if (sep == std::string_view::npos) {
        return NodeOrigin::Unknown;
    }
    const std::string scheme = to_lower_ascii(canonical_uri.substr(0, sep));
    if (scheme == "xanadu") {
        return NodeOrigin::XanaduNote;
    }
    if (scheme == "file") {
        return NodeOrigin::LocalFile;
    }

    std::string host = to_lower_ascii(extract_host(canonical_uri));
    while (!host.empty() && host.back() == '.') {
        host.pop_back();
    }
    if (host == "onion" || host.ends_with(".onion")) {
        return NodeOrigin::Onion;
    }

    if (scheme == "https" || scheme == "http") {
        return NodeOrigin::Web;
    }
    if (scheme == "gopher" || scheme == "gophers") {
        return NodeOrigin::Gopher;
    }
    if (scheme == "gemini") {
        return NodeOrigin::Gemini;
    }
    return NodeOrigin::Unknown;
}

std::string make_short_label(std::string_view canonical_uri) {
    std::string_view sv = trim_ascii(canonical_uri);
    if (sv.empty()) {
        return "(empty)";
    }
    if (const auto sep = sv.find("://"); sep != std::string_view::npos) {
        sv = sv.substr(sep + 3);
    }
    while (sv.size() > 1 && sv.back() == '/') {
        sv.remove_suffix(1);
    }
    constexpr std::size_t kMaxLabelLen = 30;
    if (sv.size() <= kMaxLabelLen) {
        return std::string(sv);
    }
    const auto slash = sv.rfind('/');
    if (slash != std::string_view::npos && slash + 1 < sv.size()) {
        const std::string_view host = sv.substr(0, sv.find('/'));
        const std::string_view tail = sv.substr(slash + 1);
        std::string compact;
        if (host.size() <= 16) {
            compact.append(host);
            compact.append("/.../");
        } else {
            compact.append(host.substr(0, 12));
            compact.append(".../");
        }
        const std::size_t rem = (kMaxLabelLen > compact.size()) ? (kMaxLabelLen - compact.size()) : 8;
        compact.append(tail.substr(0, std::min(tail.size(), rem)));
        return compact;
    }
    return std::string(sv.substr(0, kMaxLabelLen - 3)) + "...";
}

KnowledgeGraph KnowledgeGraph::build_from_link_store(
    const core::LinkStore& store,
    std::size_t max_nodes,
    std::size_t max_links) {

    KnowledgeGraph graph;

    if (auto notes = store.list_xanadu_documents(); notes.is_ok()) {
        for (const auto& uri : notes.value()) {
            (void)graph.add_node(uri, {}, max_nodes);
        }
    }

    if (auto links = store.list_all_links(max_links); links.is_ok()) {
        for (const auto& rec : links.value()) {
            (void)graph.add_edge(rec.source.doc_id.value, rec.target.doc_id.value, rec.type, max_nodes);
        }
    }

    if (auto imgs = store.list_all_image_transclusions(max_links / 2 + 1); imgs.is_ok()) {
        for (const auto& rec : imgs.value()) {
            (void)graph.add_edge(
                rec.source_doc_id.value,
                rec.target_image.origin_doc_id.value,
                core::LinkType::Transclusion,
                max_nodes);
        }
    }

    (void)graph.compute_clusters();
    graph.init_deterministic_layout();
    return graph;
}

void KnowledgeGraph::clear() noexcept {
    nodes_.clear();
    edges_.clear();
    uri_to_idx_.clear();
    edge_key_to_idx_.clear();
    last_energy_ = 0.0f;
}

std::optional<std::size_t> KnowledgeGraph::add_node(
    std::string_view raw_uri,
    std::string_view custom_label,
    std::size_t max_nodes) {

    std::string norm = normalize_graph_uri(raw_uri);
    if (norm.empty()) {
        return std::nullopt;
    }
    if (auto it = uri_to_idx_.find(norm); it != uri_to_idx_.end()) {
        if (!custom_label.empty()) {
            nodes_[it->second].label = std::string(custom_label);
        }
        return it->second;
    }
    if (nodes_.size() >= max_nodes) {
        return std::nullopt;
    }

    GraphNode node;
    node.origin = classify_uri_origin(norm);
    node.label = custom_label.empty() ? make_short_label(norm) : std::string(custom_label);
    node.canonical_uri = norm;

    const std::size_t idx = nodes_.size();
    nodes_.push_back(std::move(node));
    uri_to_idx_.emplace(std::move(norm), idx);
    return idx;
}

bool KnowledgeGraph::add_edge(
    std::string_view source_raw_uri,
    std::string_view target_raw_uri,
    core::LinkType type,
    std::size_t max_nodes) {

    const auto src_opt = add_node(source_raw_uri, {}, max_nodes);
    const auto dst_opt = add_node(target_raw_uri, {}, max_nodes);
    if (!src_opt.has_value() || !dst_opt.has_value()) {
        return false;
    }
    const std::size_t src = *src_opt;
    const std::size_t dst = *dst_opt;
    if (src == dst) {
        return false;
    }

    ++nodes_[src].out_degree;
    ++nodes_[dst].in_degree;
    if (type == core::LinkType::Transclusion) {
        ++nodes_[src].transclusion_degree;
        ++nodes_[dst].transclusion_degree;
    }

    const std::uint64_t key = make_edge_key(src, dst, type);
    if (auto it = edge_key_to_idx_.find(key); it != edge_key_to_idx_.end()) {
        ++edges_[it->second].weight;
    } else {
        const std::size_t e_idx = edges_.size();
        edges_.push_back(GraphEdge{src, dst, type, 1});
        edge_key_to_idx_.emplace(key, e_idx);
    }
    return true;
}

void KnowledgeGraph::update_node_radii() noexcept {
    for (auto& node : nodes_) {
        const std::uint32_t deg = node.in_degree + node.out_degree;
        const float bonus = std::sqrt(static_cast<float>(deg)) * 2.6f +
                            std::min(4.0f, static_cast<float>(node.transclusion_degree) * 0.8f);
        node.radius = std::clamp(8.5f + bonus, 8.5f, 24.0f);
    }
}

void KnowledgeGraph::init_deterministic_layout(std::uint64_t seed) {
    update_node_radii();
    const std::size_t n = nodes_.size();
    if (n == 0) {
        last_energy_ = 0.0f;
        return;
    }

    std::uint64_t rng = seed;
    const float base_radius = std::max(45.0f, 28.0f * std::sqrt(static_cast<float>(n)));
    for (std::size_t i = 0; i < n; ++i) {
        if (nodes_[i].pinned) {
            nodes_[i].vx = 0.0f;
            nodes_[i].vy = 0.0f;
            continue;
        }
        const float angle = kTwoPi * (static_cast<float>(i) / static_cast<float>(n));
        const float jitter_r = static_cast<float>(splitmix64(rng) & 0xFFFFU) / 65535.0f;
        const float r = (n == 1) ? 0.0f : base_radius * (0.75f + 0.5f * jitter_r);
        nodes_[i].x = r * std::cos(angle);
        nodes_[i].y = r * std::sin(angle);
        nodes_[i].vx = 0.0f;
        nodes_[i].vy = 0.0f;
    }
    last_energy_ = 0.0f;
}

float KnowledgeGraph::step(const ForceLayoutConfig& cfg) {
    const std::size_t n = nodes_.size();
    if (n == 0) {
        last_energy_ = 0.0f;
        return 0.0f;
    }

    std::vector<float> fx(n, 0.0f);
    std::vector<float> fy(n, 0.0f);

    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = i + 1; j < n; ++j) {
            float dx = nodes_[j].x - nodes_[i].x;
            float dy = nodes_[j].y - nodes_[i].y;
            float dist_sq = dx * dx + dy * dy;
            if (dist_sq < 1.0f) {
                const float angle = static_cast<float>((i * 31U + j * 17U) % 360U) * (kTwoPi / 360.0f);
                dx = std::cos(angle);
                dy = std::sin(angle);
                dist_sq = 1.0f;
            }
            const float dist = std::sqrt(dist_sq);
            const float force = cfg.repulsion_k / dist_sq;
            const float ux = dx / dist;
            const float uy = dy / dist;
            fx[i] -= ux * force;
            fy[i] -= uy * force;
            fx[j] += ux * force;
            fy[j] += uy * force;
        }
    }

    for (const auto& edge : edges_) {
        const std::size_t u = edge.source_idx;
        const std::size_t v = edge.target_idx;
        if (u >= n || v >= n) continue;

        const float dx = nodes_[v].x - nodes_[u].x;
        const float dy = nodes_[v].y - nodes_[u].y;
        const float dist = std::max(1.0f, std::sqrt(dx * dx + dy * dy));
        const float target_len = (edge.type == core::LinkType::Transclusion)
            ? (cfg.rest_length * 0.78f)
            : cfg.rest_length;
        const float weight_scale = 1.0f + std::min(2.0f, 0.25f * static_cast<float>(edge.weight - 1U));
        const float force = cfg.spring_k * weight_scale * (dist - target_len);
        const float ux = dx / dist;
        const float uy = dy / dist;

        fx[u] += ux * force;
        fy[u] += uy * force;
        fx[v] -= ux * force;
        fy[v] -= uy * force;
    }

    float energy = 0.0f;
    for (std::size_t i = 0; i < n; ++i) {
        auto& node = nodes_[i];
        if (node.pinned) {
            node.vx = 0.0f;
            node.vy = 0.0f;
            continue;
        }
        fx[i] -= node.x * cfg.gravity_k;
        fy[i] -= node.y * cfg.gravity_k;

        node.vx = (node.vx + fx[i] * cfg.dt) * cfg.damping;
        node.vy = (node.vy + fy[i] * cfg.dt) * cfg.damping;

        const float speed = std::sqrt(node.vx * node.vx + node.vy * node.vy);
        if (speed > cfg.max_step_delta && speed > 0.0f) {
            const float scale = cfg.max_step_delta / speed;
            node.vx *= scale;
            node.vy *= scale;
        }

        if (std::isfinite(node.vx) && std::isfinite(node.vy)) {
            node.x += node.vx * cfg.dt;
            node.y += node.vy * cfg.dt;
            energy += node.vx * node.vx + node.vy * node.vy;
        } else {
            node.vx = 0.0f;
            node.vy = 0.0f;
        }
    }

    last_energy_ = energy;
    return energy;
}

float KnowledgeGraph::solve(int max_iterations, float stop_energy, const ForceLayoutConfig& cfg) {
    float energy = 0.0f;
    for (int iter = 0; iter < max_iterations; ++iter) {
        energy = step(cfg);
        if (energy <= stop_energy) {
            break;
        }
    }
    return energy;
}

std::uint32_t KnowledgeGraph::compute_clusters() {
    const std::size_t n = nodes_.size();
    if (n == 0) {
        return 0;
    }

    std::vector<std::vector<std::size_t>> adj(n);
    for (const auto& edge : edges_) {
        if (edge.source_idx < n && edge.target_idx < n) {
            adj[edge.source_idx].push_back(edge.target_idx);
            adj[edge.target_idx].push_back(edge.source_idx);
        }
    }

    std::vector<bool> visited(n, false);
    std::uint32_t cluster_count = 0;
    std::queue<std::size_t> q;

    for (std::size_t start = 0; start < n; ++start) {
        if (visited[start]) {
            continue;
        }
        visited[start] = true;
        nodes_[start].cluster_id = cluster_count;
        q.push(start);

        while (!q.empty()) {
            const std::size_t cur = q.front();
            q.pop();
            for (const std::size_t nb : adj[cur]) {
                if (!visited[nb]) {
                    visited[nb] = true;
                    nodes_[nb].cluster_id = cluster_count;
                    q.push(nb);
                }
            }
        }
        ++cluster_count;
    }

    return cluster_count;
}

std::vector<std::size_t> KnowledgeGraph::shortest_path(
    std::size_t source_idx,
    std::size_t target_idx) const {

    const std::size_t n = nodes_.size();
    if (source_idx >= n || target_idx >= n) {
        return {};
    }
    if (source_idx == target_idx) {
        return {source_idx};
    }

    std::vector<std::vector<std::size_t>> adj(n);
    for (const auto& edge : edges_) {
        if (edge.source_idx < n && edge.target_idx < n) {
            adj[edge.source_idx].push_back(edge.target_idx);
            adj[edge.target_idx].push_back(edge.source_idx);
        }
    }
    for (auto& list : adj) {
        std::sort(list.begin(), list.end());
        list.erase(std::unique(list.begin(), list.end()), list.end());
    }

    constexpr std::size_t kNone = std::numeric_limits<std::size_t>::max();
    std::vector<std::size_t> parent(n, kNone);
    std::vector<bool> visited(n, false);
    std::queue<std::size_t> q;

    visited[source_idx] = true;
    q.push(source_idx);

    while (!q.empty()) {
        const std::size_t cur = q.front();
        q.pop();
        if (cur == target_idx) {
            break;
        }
        for (const std::size_t nb : adj[cur]) {
            if (!visited[nb]) {
                visited[nb] = true;
                parent[nb] = cur;
                q.push(nb);
            }
        }
    }

    if (!visited[target_idx]) {
        return {};
    }

    std::vector<std::size_t> path;
    for (std::size_t cur = target_idx; cur != kNone; cur = parent[cur]) {
        path.push_back(cur);
        if (cur == source_idx) {
            break;
        }
    }
    std::reverse(path.begin(), path.end());
    return path;
}

std::optional<std::size_t> KnowledgeGraph::find_node(std::string_view raw_uri) const {
    const std::string norm = normalize_graph_uri(raw_uri);
    if (auto it = uri_to_idx_.find(norm); it != uri_to_idx_.end()) {
        return it->second;
    }
    return std::nullopt;
}

std::optional<std::size_t> KnowledgeGraph::hit_test(
    float world_x, float world_y, float padding) const noexcept {

    std::optional<std::size_t> best;
    float best_dist_sq = 0.0f;
    for (std::size_t i = 0; i < nodes_.size(); ++i) {
        const auto& node = nodes_[i];
        const float dx = world_x - node.x;
        const float dy = world_y - node.y;
        const float r = node.radius + padding;
        const float dist_sq = dx * dx + dy * dy;
        if (dist_sq <= r * r && (!best.has_value() || dist_sq < best_dist_sq)) {
            best = i;
            best_dist_sq = dist_sq;
        }
    }
    return best;
}

std::vector<std::size_t> KnowledgeGraph::neighbors_of(std::size_t node_idx) const {
    std::vector<std::size_t> out;
    if (node_idx >= nodes_.size()) {
        return out;
    }
    for (const auto& edge : edges_) {
        if (edge.source_idx == node_idx) {
            out.push_back(edge.target_idx);
        } else if (edge.target_idx == node_idx) {
            out.push_back(edge.source_idx);
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

GraphBounds KnowledgeGraph::compute_bounds() const noexcept {
    GraphBounds b;
    if (nodes_.empty()) {
        return b;
    }
    b.min_x = nodes_[0].x - nodes_[0].radius;
    b.max_x = nodes_[0].x + nodes_[0].radius;
    b.min_y = nodes_[0].y - nodes_[0].radius;
    b.max_y = nodes_[0].y + nodes_[0].radius;
    for (std::size_t i = 1; i < nodes_.size(); ++i) {
        const auto& n = nodes_[i];
        b.min_x = std::min(b.min_x, n.x - n.radius);
        b.max_x = std::max(b.max_x, n.x + n.radius);
        b.min_y = std::min(b.min_y, n.y - n.radius);
        b.max_y = std::max(b.max_y, n.y + n.radius);
    }
    return b;
}

} // namespace xanadu::graph
