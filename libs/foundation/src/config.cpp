#include <xanadu/foundation/config.hpp>

#include <charconv>
#include <fstream>
#include <sstream>

namespace xanadu::foundation {

namespace {

std::string_view trim_ws(std::string_view sv) noexcept {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n')) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n')) {
        sv.remove_suffix(1);
    }
    return sv;
}

} // namespace

void ConfigStore::set(std::string key, std::string value) {
    entries_[std::move(key)] = std::move(value);
}

void ConfigStore::set_bool(std::string key, bool value) {
    entries_[std::move(key)] = value ? "true" : "false";
}

void ConfigStore::set_int(std::string key, std::int64_t value) {
    entries_[std::move(key)] = std::to_string(value);
}

std::optional<std::string_view> ConfigStore::get(std::string_view key) const noexcept {
    if (auto it = entries_.find(key); it != entries_.end()) {
        return std::string_view(it->second);
    }
    return std::nullopt;
}

std::string ConfigStore::get_string(std::string_view key, std::string_view fallback) const {
    if (auto v = get(key); v.has_value()) {
        return std::string(*v);
    }
    return std::string(fallback);
}

bool ConfigStore::get_bool(std::string_view key, bool fallback) const noexcept {
    auto v = get(key);
    if (!v.has_value()) return fallback;
    if (*v == "true" || *v == "1" || *v == "yes" || *v == "on") return true;
    if (*v == "false" || *v == "0" || *v == "no" || *v == "off") return false;
    return fallback;
}

std::int64_t ConfigStore::get_int(std::string_view key, std::int64_t fallback) const noexcept {
    auto v = get(key);
    if (!v.has_value()) return fallback;
    std::int64_t out = 0;
    const auto [ptr, ec] = std::from_chars(v->data(), v->data() + v->size(), out);
    if (ec != std::errc{} || ptr != v->data() + v->size()) return fallback;
    return out;
}

void ConfigStore::parse_text(std::string_view text) {
    std::size_t pos = 0;
    while (pos < text.size()) {
        std::size_t nl = text.find('\n', pos);
        if (nl == std::string_view::npos) nl = text.size();
        const std::string_view line = trim_ws(text.substr(pos, nl - pos));
        pos = (nl < text.size()) ? (nl + 1) : text.size();
        if (line.empty() || line.front() == '#' || line.front() == ';') continue;
        const std::size_t eq = line.find('=');
        if (eq == std::string_view::npos) continue;
        const std::string_view k = trim_ws(line.substr(0, eq));
        const std::string_view v = trim_ws(line.substr(eq + 1));
        if (!k.empty()) {
            entries_[std::string(k)] = std::string(v);
        }
    }
}

std::string ConfigStore::serialize_text() const {
    std::string out;
    for (const auto& [k, v] : entries_) {
        out.append(k);
        out.append(" = ");
        out.append(v);
        out.push_back('\n');
    }
    return out;
}

bool ConfigStore::load_from_file(const std::filesystem::path& path) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.good()) return false;
    std::ostringstream oss;
    oss << ifs.rdbuf();
    parse_text(oss.str());
    return true;
}

bool ConfigStore::save_to_file(const std::filesystem::path& path) const {
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs.good()) return false;
    const std::string data = serialize_text();
    ofs.write(data.data(), static_cast<std::streamsize>(data.size()));
    return ofs.good();
}

} // namespace xanadu::foundation
