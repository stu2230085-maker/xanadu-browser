#pragma once

#include <xanadu/foundation/result.hpp>

#include <cstdint>
#include <string>
#include <string_view>

namespace xanadu::net {

enum class Scheme : std::uint8_t {
    Https,
    Http,
    Gopher,
    Gophers,
    Gemini,
    File,
    Xanadu
};

enum class GopherItemKind : char {
    TextFile = '0',
    SubMenu = '1',
    CsoPhoneBook = '2',
    Error = '3',
    BinHex = '4',
    DosArchive = '5',
    Uuencoded = '6',
    Search = '7',
    Telnet = '8',
    Binary = '9',
    Gif = 'g',
    Image = 'I',
    HtmlUrl = 'h',
    Info = 'i',
    Sound = 's'
};

struct ParsedUri {
    Scheme scheme{Scheme::Https};
    std::string host;
    std::uint16_t port{0};
    std::string path;
    std::string query;
    std::string fragment;

    // Populated when scheme is Gopher or Gophers
    GopherItemKind gopher_type{GopherItemKind::SubMenu};
    std::string gopher_selector;

    [[nodiscard]] std::string canonical_str(bool include_fragment = false) const;
    [[nodiscard]] std::string file_path_utf8() const;

    auto operator<=>(const ParsedUri&) const = default;
};

enum class UriError : std::uint8_t {
    Empty,
    UnsupportedScheme,
    MalformedAuthority,
    InvalidPort,
    RelativeWithoutBase
};

[[nodiscard]] std::string_view scheme_name(Scheme scheme) noexcept;
[[nodiscard]] std::uint16_t default_port(Scheme scheme) noexcept;
[[nodiscard]] std::string percent_decode(std::string_view input);

[[nodiscard]] Result<ParsedUri, UriError> parse_uri(std::string_view raw_uri);
[[nodiscard]] Result<ParsedUri, UriError> resolve_uri(const ParsedUri& base, std::string_view href);

} // namespace xanadu::net
