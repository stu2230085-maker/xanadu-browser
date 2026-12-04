#include <xanadu/net/uri.hpp>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <vector>

namespace xanadu::net {

namespace {

std::string_view trim_ascii_whitespace(std::string_view sv) noexcept {
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front())) != 0) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back())) != 0) {
        sv.remove_suffix(1);
    }
    return sv;
}

std::string to_lower_ascii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

bool is_valid_scheme_char(char c, bool first) noexcept {
    const auto uc = static_cast<unsigned char>(c);
    if (std::isalpha(uc) != 0) {
        return true;
    }
    if (first) {
        return false;
    }
    return std::isdigit(uc) != 0 || c == '+' || c == '-' || c == '.';
}

bool has_explicit_scheme(std::string_view sv, std::size_t& colon_pos) noexcept {
    const std::size_t pos = sv.find(':');
    if (pos == std::string_view::npos || pos == 0) {
        return false;
    }
    for (std::size_t i = 0; i < pos; ++i) {
        if (!is_valid_scheme_char(sv[i], i == 0)) {
            return false;
        }
    }
    colon_pos = pos;
    return true;
}

std::string normalize_dot_segments(std::string_view path) {
    if (path.empty()) {
        return "/";
    }
    const bool leading_slash = (path.front() == '/');
    const bool trailing_slash = (path.size() > 1 && path.back() == '/');

    std::vector<std::string_view> stack;
    std::size_t pos = 0;
    while (pos < path.size()) {
        while (pos < path.size() && path[pos] == '/') {
            ++pos;
        }
        if (pos >= path.size()) {
            break;
        }
        std::size_t next = path.find('/', pos);
        if (next == std::string_view::npos) {
            next = path.size();
        }
        std::string_view seg = path.substr(pos, next - pos);
        if (seg == ".") {
            // Skip current directory segment
        } else if (seg == "..") {
            if (!stack.empty()) {
                stack.pop_back();
            }
        } else {
            stack.push_back(seg);
        }
        pos = next;
    }

    std::string result;
    if (leading_slash) {
        result.push_back('/');
    }
    for (std::size_t i = 0; i < stack.size(); ++i) {
        if (i > 0) {
            result.push_back('/');
        }
        result.append(stack[i]);
    }
    if (trailing_slash && !result.empty() && result.back() != '/') {
        result.push_back('/');
    }
    if (result.empty() && leading_slash) {
        return "/";
    }
    return result;
}

int hex_digit_value(char c) noexcept {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

bool is_known_gopher_type(char c) noexcept {
    switch (c) {
        case '0': case '1': case '2': case '3': case '4':
        case '5': case '6': case '7': case '8': case '9':
        case 'g': case 'I': case 'h': case 'i': case 's':
            return true;
        default:
            return false;
    }
}

void parse_gopher_path_fields(ParsedUri& uri) {
    // RFC 4266: gopher://<host>:<port>/<gophertype><selector>
    if (uri.path.empty() || uri.path == "/") {
        uri.path = "/";
        uri.gopher_type = GopherItemKind::SubMenu;
        uri.gopher_selector.clear();
        return;
    }
    if (uri.path.size() >= 2 && uri.path[0] == '/' && is_known_gopher_type(uri.path[1])) {
        uri.gopher_type = static_cast<GopherItemKind>(uri.path[1]);
        uri.gopher_selector = percent_decode(std::string_view(uri.path).substr(2));
    } else {
        uri.gopher_type = GopherItemKind::SubMenu;
        uri.gopher_selector = percent_decode(uri.path);
    }
}

} // namespace

std::string_view scheme_name(Scheme scheme) noexcept {
    switch (scheme) {
        case Scheme::Https:   return "https";
        case Scheme::Http:    return "http";
        case Scheme::Gopher:  return "gopher";
        case Scheme::Gophers: return "gophers";
        case Scheme::Gemini:  return "gemini";
        case Scheme::File:    return "file";
        case Scheme::Xanadu:  return "xanadu";
    }
    return "https";
}

std::uint16_t default_port(Scheme scheme) noexcept {
    switch (scheme) {
        case Scheme::Https:   return 443;
        case Scheme::Http:    return 80;
        case Scheme::Gopher:  return 70;
        case Scheme::Gophers: return 70;
        case Scheme::Gemini:  return 1965;
        case Scheme::File:    return 0;
        case Scheme::Xanadu:  return 0;
    }
    return 0;
}

std::string percent_decode(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    for (std::size_t i = 0; i < input.size(); ++i) {
        if (input[i] == '%' && i + 2 < input.size()) {
            const int hi = hex_digit_value(input[i + 1]);
            const int lo = hex_digit_value(input[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
                continue;
            }
        }
        out.push_back(input[i]);
    }
    return out;
}

std::string ParsedUri::canonical_str(bool include_fragment) const {
    std::string out;
    out.append(scheme_name(scheme));
    out.append("://");
    out.append(host);

    const std::uint16_t def_port = default_port(scheme);
    if (port != 0 && port != def_port) {
        out.push_back(':');
        out.append(std::to_string(port));
    }

    if (scheme == Scheme::File) {
        if (path.empty() || path.front() != '/') {
            out.push_back('/');
        }
        out.append(path);
    } else if (!path.empty()) {
        if (path.front() != '/') {
            out.push_back('/');
        }
        out.append(path);
    } else if (scheme != Scheme::Xanadu) {
        out.push_back('/');
    }

    if (!query.empty()) {
        out.push_back('?');
        out.append(query);
    }
    if (include_fragment && !fragment.empty()) {
        out.push_back('#');
        out.append(fragment);
    }
    return out;
}

std::string ParsedUri::file_path_utf8() const {
    std::string decoded = percent_decode(path);
    // Handle Windows drive letter form: "/C:/path/to/file" -> "C:/path/to/file"
    if (decoded.size() >= 3 && decoded[0] == '/' &&
        std::isalpha(static_cast<unsigned char>(decoded[1])) != 0 && decoded[2] == ':') {
        decoded.erase(0, 1);
    }
    return decoded;
}

Result<ParsedUri, UriError> parse_uri(std::string_view raw_uri) {
    raw_uri = trim_ascii_whitespace(raw_uri);
    if (raw_uri.empty()) {
        return make_err(UriError::Empty);
    }

    std::size_t colon_pos = 0;
    if (!has_explicit_scheme(raw_uri, colon_pos)) {
        return make_err(UriError::RelativeWithoutBase);
    }

    const std::string scheme_lower = to_lower_ascii(raw_uri.substr(0, colon_pos));
    ParsedUri out;
    if (scheme_lower == "https") {
        out.scheme = Scheme::Https;
    } else if (scheme_lower == "http") {
        out.scheme = Scheme::Http;
    } else if (scheme_lower == "gopher") {
        out.scheme = Scheme::Gopher;
    } else if (scheme_lower == "gophers") {
        out.scheme = Scheme::Gophers;
    } else if (scheme_lower == "gemini") {
        out.scheme = Scheme::Gemini;
    } else if (scheme_lower == "file") {
        out.scheme = Scheme::File;
    } else if (scheme_lower == "xanadu") {
        out.scheme = Scheme::Xanadu;
    } else {
        return make_err(UriError::UnsupportedScheme);
    }

    out.port = default_port(out.scheme);

    std::string_view rest = raw_uri.substr(colon_pos + 1);
    if (!rest.starts_with("//")) {
        return make_err(UriError::MalformedAuthority);
    }
    rest.remove_prefix(2);

    // Strip fragment
    if (const std::size_t hash_pos = rest.find('#'); hash_pos != std::string_view::npos) {
        out.fragment = std::string(rest.substr(hash_pos + 1));
        rest = rest.substr(0, hash_pos);
    }

    // Strip query
    if (const std::size_t q_pos = rest.find('?'); q_pos != std::string_view::npos) {
        out.query = std::string(rest.substr(q_pos + 1));
        rest = rest.substr(0, q_pos);
    }

    // Split authority and path
    std::string_view authority;
    std::string_view raw_path;
    if (const std::size_t slash_pos = rest.find('/'); slash_pos != std::string_view::npos) {
        authority = rest.substr(0, slash_pos);
        raw_path = rest.substr(slash_pos);
    } else {
        authority = rest;
        raw_path = "/";
    }

    if (out.scheme == Scheme::File) {
        // file:///path or file://localhost/path
        if (!authority.empty() && to_lower_ascii(authority) != "localhost") {
            out.host = to_lower_ascii(authority);
        }
        std::string normalized_file_path(raw_path);
        std::replace(normalized_file_path.begin(), normalized_file_path.end(), '\\', '/');
        out.path = normalized_file_path;
        return out;
    }

    if (authority.empty()) {
        return make_err(UriError::MalformedAuthority);
    }

    // Parse host[:port] (supporting IPv6 literal [::1]:8080)
    std::string_view host_part = authority;
    std::string_view port_part;
    if (authority.front() == '[') {
        const std::size_t close_bracket = authority.find(']');
        if (close_bracket == std::string_view::npos) {
            return make_err(UriError::MalformedAuthority);
        }
        host_part = authority.substr(0, close_bracket + 1);
        if (close_bracket + 1 < authority.size()) {
            if (authority[close_bracket + 1] != ':') {
                return make_err(UriError::MalformedAuthority);
            }
            port_part = authority.substr(close_bracket + 2);
        }
    } else if (const std::size_t port_colon = authority.rfind(':'); port_colon != std::string_view::npos) {
        host_part = authority.substr(0, port_colon);
        port_part = authority.substr(port_colon + 1);
    }

    if (host_part.empty()) {
        return make_err(UriError::MalformedAuthority);
    }
    out.host = to_lower_ascii(host_part);

    if (!port_part.empty()) {
        std::uint32_t parsed_port = 0;
        const auto [ptr, ec] = std::from_chars(port_part.data(), port_part.data() + port_part.size(), parsed_port);
        if (ec != std::errc{} || ptr != port_part.data() + port_part.size() || parsed_port == 0 || parsed_port > 65535) {
            return make_err(UriError::InvalidPort);
        }
        out.port = static_cast<std::uint16_t>(parsed_port);
    }

    if (out.scheme == Scheme::Gopher || out.scheme == Scheme::Gophers) {
        out.path = std::string(raw_path);
        parse_gopher_path_fields(out);
    } else {
        out.path = normalize_dot_segments(raw_path);
    }

    return out;
}

Result<ParsedUri, UriError> resolve_uri(const ParsedUri& base, std::string_view href) {
    href = trim_ascii_whitespace(href);
    if (href.empty()) {
        return base;
    }

    std::size_t colon_pos = 0;
    if (has_explicit_scheme(href, colon_pos)) {
        return parse_uri(href);
    }

    if (href.starts_with("//")) {
        std::string combined(scheme_name(base.scheme));
        combined.push_back(':');
        combined.append(href);
        return parse_uri(combined);
    }

    ParsedUri out = base;
    if (href.front() == '#') {
        out.fragment = std::string(href.substr(1));
        return out;
    }

    // Separate fragment and query from relative href
    out.fragment.clear();
    if (const std::size_t hash_pos = href.find('#'); hash_pos != std::string_view::npos) {
        out.fragment = std::string(href.substr(hash_pos + 1));
        href = href.substr(0, hash_pos);
    }

    if (href.starts_with('?')) {
        out.query = std::string(href.substr(1));
        return out;
    }

    out.query.clear();
    if (const std::size_t q_pos = href.find('?'); q_pos != std::string_view::npos) {
        out.query = std::string(href.substr(q_pos + 1));
        href = href.substr(0, q_pos);
    }

    if (!href.empty()) {
        if (href.front() == '/') {
            out.path = normalize_dot_segments(href);
        } else {
            std::string merged;
            if (const std::size_t last_slash = base.path.rfind('/'); last_slash != std::string::npos) {
                merged = base.path.substr(0, last_slash + 1);
            } else {
                merged = "/";
            }
            merged.append(href);
            out.path = normalize_dot_segments(merged);
        }
    }

    if (out.scheme == Scheme::Gopher || out.scheme == Scheme::Gophers) {
        parse_gopher_path_fields(out);
    }
    return out;
}

} // namespace xanadu::net
