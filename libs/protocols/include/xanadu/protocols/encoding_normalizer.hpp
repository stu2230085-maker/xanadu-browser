#pragma once

#include <xanadu/protocols/ingest_router.hpp>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace xanadu::ingest {

struct NormalizedText {
    std::string utf8_text;
    std::string detected_encoding{"UTF-8"};
    std::vector<IngestWarning> warnings;
};

// Detects encoding (BOM -> HTTP header charset -> HTML <meta> prescan -> valid UTF-8 -> Shift_JIS/EUC-JP heuristic -> windows-1252)
// and decodes into guaranteed valid UTF-8 using lexbor's built-in WHATWG Encoding module.
[[nodiscard]] NormalizedText normalize_to_utf8(
    std::span<const std::uint8_t> raw_bytes,
    std::string_view header_charset = {},
    bool scan_html_meta = true);

} // namespace xanadu::ingest
