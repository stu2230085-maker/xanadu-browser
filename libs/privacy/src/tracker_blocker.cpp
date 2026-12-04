#include <xanadu/privacy/tracker_blocker.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <fstream>
#include <sstream>

namespace xanadu::privacy {

namespace {

constexpr const char* kBuiltinRules =
#include "builtin_blocklist.inc"
;

std::string_view trim_ascii(std::string_view sv) noexcept {
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front())) != 0) sv.remove_prefix(1);
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back())) != 0) sv.remove_suffix(1);
    return sv;
}

std::string normalize_host(std::string_view sv) {
    sv = trim_ascii(sv);
    while (!sv.empty() && sv.front() == '.') sv.remove_prefix(1);
    while (!sv.empty() && sv.back() == '.') sv.remove_suffix(1);
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

// Extracts a domain from hosts format ("0.0.0.0 host"), Adblock ("||host^"), or plain domain line.
std::string parse_rule_line(std::string_view line) {
    // Strip inline comments
    if (const std::size_t hash = line.find('#'); hash != std::string_view::npos) {
        line = line.substr(0, hash);
    }
    line = trim_ascii(line);
    if (line.empty() || line.front() == '!' || line.front() == '[') {
        return {};
    }

    // Adblock domain rule: "||tracker.example^"
    if (line.starts_with("||")) {
        line.remove_prefix(2);
        const std::size_t sep = line.find_first_of("^/$");
        if (sep != std::string_view::npos) {
            line = line.substr(0, sep);
        }
        return normalize_host(line);
    }

    // Standard hosts line: "<ip> <domain>"
    const std::size_t ws = line.find_first_of(" \t");
    if (ws != std::string_view::npos) {
        const std::string_view first = line.substr(0, ws);
        if (first == "0.0.0.0" || first == "127.0.0.1" || first == "::1" || first == "::") {
            std::string_view rest = trim_ascii(line.substr(ws + 1));
            if (const std::size_t ws2 = rest.find_first_of(" \t"); ws2 != std::string_view::npos) {
                rest = rest.substr(0, ws2);
            }
            const std::string dom = normalize_host(rest);
            if (dom == "localhost" || dom == "localhost.localdomain") return {};
            return dom;
        }
    }

    // Plain domain rule (reject if whitespace remains)
    if (line.find_first_of(" \t/") != std::string_view::npos) {
        return {};
    }
    return normalize_host(line);
}

} // namespace

void TrackerBlocker::clear() noexcept {
    arena_.clear();
    slices_.clear();
}

void TrackerBlocker::rebuild_index(std::vector<std::string>& raw_domains) {
    // Merge existing domains with newly parsed ones, deduplicate, and pack into one flat arena
    for (const auto& s : slices_) {
        raw_domains.emplace_back(slice_view(s));
    }
    std::sort(raw_domains.begin(), raw_domains.end());
    raw_domains.erase(std::unique(raw_domains.begin(), raw_domains.end()), raw_domains.end());

    arena_.clear();
    slices_.clear();
    std::size_t total_chars = 0;
    for (const auto& d : raw_domains) total_chars += d.size();
    arena_.reserve(total_chars);
    slices_.reserve(raw_domains.size());

    for (const auto& d : raw_domains) {
        if (d.empty()) continue;
        const auto off = static_cast<std::uint32_t>(arena_.size());
        const auto len = static_cast<std::uint32_t>(d.size());
        arena_.append(d);
        slices_.push_back(DomainSlice{off, len});
    }
}

void TrackerBlocker::load_builtin_defaults() {
    load_rules_text(kBuiltinRules);
}

void TrackerBlocker::load_rules_text(std::string_view rules_text) {
    std::vector<std::string> domains;
    std::size_t pos = 0;
    while (pos < rules_text.size()) {
        std::size_t nl = rules_text.find('\n', pos);
        if (nl == std::string_view::npos) nl = rules_text.size();
        std::string dom = parse_rule_line(rules_text.substr(pos, nl - pos));
        if (!dom.empty()) {
            domains.push_back(std::move(dom));
        }
        pos = (nl < rules_text.size()) ? (nl + 1) : rules_text.size();
    }
    if (!domains.empty()) {
        rebuild_index(domains);
    }
}

bool TrackerBlocker::load_rules_file(const std::filesystem::path& path) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.good()) return false;
    std::ostringstream oss;
    oss << ifs.rdbuf();
    load_rules_text(oss.str());
    return true;
}

bool TrackerBlocker::is_blocked(std::string_view host) const noexcept {
    if (!enabled_ || slices_.empty() || host.empty()) {
        return false;
    }

    // Stack-allocated lowercase buffer (zero heap allocations for all valid DNS names <= 255 bytes)
    std::array<char, 260> buf{};
    host = trim_ascii(host);
    while (!host.empty() && host.back() == '.') host.remove_suffix(1);
    if (host.empty() || host.size() >= buf.size()) {
        return false;
    }
    for (std::size_t i = 0; i < host.size(); ++i) {
        buf[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(host[i])));
    }
    std::string_view cur(buf.data(), host.size());

    // Probe exact host, then walk dot boundaries: "a.b.tracker.net" -> "b.tracker.net" -> "tracker.net"
    while (!cur.empty()) {
        auto it = std::lower_bound(slices_.begin(), slices_.end(), cur,
            [this](DomainSlice s, std::string_view target) {
                return slice_view(s) < target;
            });
        if (it != slices_.end() && slice_view(*it) == cur) {
            return true;
        }
        const std::size_t dot = cur.find('.');
        if (dot == std::string_view::npos) {
            break;
        }
        cur.remove_prefix(dot + 1);
    }
    return false;
}

} // namespace xanadu::privacy
