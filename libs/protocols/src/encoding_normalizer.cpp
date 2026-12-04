#include <xanadu/protocols/encoding_normalizer.hpp>

#include <xanadu/foundation/utf8.hpp>

#include <lexbor/encoding/encoding.h>

#include <algorithm>
#include <array>
#include <cctype>

namespace xanadu::ingest {

namespace {

std::string to_lower_ascii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

std::string prescan_html_meta_charset(std::span<const std::uint8_t> raw_bytes) {
    const std::size_t limit = std::min<std::size_t>(raw_bytes.size(), 1024);
    std::string head(reinterpret_cast<const char*>(raw_bytes.data()), limit);
    const std::string lower = to_lower_ascii(head);

    std::size_t pos = 0;
    while ((pos = lower.find("charset", pos)) != std::string::npos) {
        pos += 7;
        while (pos < lower.size() && (lower[pos] == ' ' || lower[pos] == '\t' || lower[pos] == '\r' || lower[pos] == '\n')) {
            ++pos;
        }
        if (pos >= lower.size() || lower[pos] != '=') {
            continue;
        }
        ++pos;
        while (pos < lower.size() && (lower[pos] == ' ' || lower[pos] == '\t' || lower[pos] == '\r' || lower[pos] == '\n')) {
            ++pos;
        }
        char quote = 0;
        if (pos < lower.size() && (lower[pos] == '"' || lower[pos] == '\'')) {
            quote = lower[pos++];
        }
        const std::size_t start = pos;
        while (pos < lower.size()) {
            const char c = lower[pos];
            if ((quote != 0 && c == quote) ||
                (quote == 0 && (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == ';' || c == '>' || c == '/' || c == '"' || c == '\''))) {
                break;
            }
            ++pos;
        }
        if (pos > start) {
            return head.substr(start, pos - start);
        }
    }
    return {};
}

bool looks_like_shift_jis(std::span<const std::uint8_t> bytes) noexcept {
    std::size_t valid_pairs = 0;
    std::size_t invalid_bytes = 0;
    std::size_t i = 0;
    const std::size_t n = std::min<std::size_t>(bytes.size(), 8192);
    while (i < n) {
        const std::uint8_t b = bytes[i];
        if (b <= 0x7F || (b >= 0xA1 && b <= 0xDF)) {
            ++i;
            continue;
        }
        if (((b >= 0x81 && b <= 0x9F) || (b >= 0xE0 && b <= 0xFC)) && i + 1 < n) {
            const std::uint8_t b2 = bytes[i + 1];
            if ((b2 >= 0x40 && b2 <= 0x7E) || (b2 >= 0x80 && b2 <= 0xFC)) {
                ++valid_pairs;
                i += 2;
                continue;
            }
        }
        ++invalid_bytes;
        ++i;
    }
    return valid_pairs > 0 && invalid_bytes == 0;
}

bool looks_like_euc_jp(std::span<const std::uint8_t> bytes) noexcept {
    std::size_t valid_pairs = 0;
    std::size_t invalid_bytes = 0;
    std::size_t i = 0;
    const std::size_t n = std::min<std::size_t>(bytes.size(), 8192);
    while (i < n) {
        const std::uint8_t b = bytes[i];
        if (b <= 0x7F) {
            ++i;
            continue;
        }
        if (b >= 0xA1 && b <= 0xFE && i + 1 < n && bytes[i + 1] >= 0xA1 && bytes[i + 1] <= 0xFE) {
            ++valid_pairs;
            i += 2;
            continue;
        }
        if (b == 0x8E && i + 1 < n && bytes[i + 1] >= 0xA1 && bytes[i + 1] <= 0xDF) {
            ++valid_pairs;
            i += 2;
            continue;
        }
        ++invalid_bytes;
        ++i;
    }
    return valid_pairs > 0 && invalid_bytes == 0;
}

void append_codepoint_utf8(std::string& out, lxb_codepoint_t cp) {
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | ((cp >> 6) & 0x1F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | ((cp >> 12) & 0x0F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0x10FFFF) {
        out.push_back(static_cast<char>(0xF0 | ((cp >> 18) & 0x07)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.append("\xEF\xBF\xBD");
    }
}

std::string decode_with_lexbor(
    const lxb_encoding_data_t* enc_data,
    std::span<const std::uint8_t> bytes,
    bool& out_had_replacement) {

    out_had_replacement = false;
    lxb_encoding_decode_t ctx;
    if (lxb_encoding_decode_init_single(&ctx, enc_data) != LXB_STATUS_OK) {
        return core::utf8::sanitize(
            std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
    }

    std::string out;
    out.reserve(bytes.size() + bytes.size() / 4);

    const lxb_char_t* p = reinterpret_cast<const lxb_char_t*>(bytes.data());
    const lxb_char_t* end = p + bytes.size();
    while (p < end) {
        const lxb_codepoint_t cp = enc_data->decode_single(&ctx, &p, end);
        if (cp == LXB_ENCODING_DECODE_CONTINUE) {
            break;
        }
        if (cp == LXB_ENCODING_DECODE_ERROR) {
            out_had_replacement = true;
            out.append("\xEF\xBF\xBD");
        } else {
            append_codepoint_utf8(out, cp);
        }
    }

    if (lxb_encoding_decode_finish_single(&ctx) != LXB_STATUS_OK) {
        out_had_replacement = true;
        out.append("\xEF\xBF\xBD");
    }
    return out;
}

} // namespace

NormalizedText normalize_to_utf8(
    std::span<const std::uint8_t> raw_bytes,
    std::string_view header_charset,
    bool scan_html_meta) {

    NormalizedText result;
    if (raw_bytes.empty()) {
        return result;
    }

    // 1. BOM detection
    if (raw_bytes.size() >= 3 && raw_bytes[0] == 0xEF && raw_bytes[1] == 0xBB && raw_bytes[2] == 0xBF) {
        raw_bytes = raw_bytes.subspan(3);
        const std::string_view sv(reinterpret_cast<const char*>(raw_bytes.data()), raw_bytes.size());
        result.utf8_text = core::utf8::sanitize(sv);
        result.detected_encoding = "UTF-8";
        return result;
    }

    const lxb_encoding_data_t* enc_data = nullptr;
    if (raw_bytes.size() >= 2 && raw_bytes[0] == 0xFF && raw_bytes[1] == 0xFE) {
        raw_bytes = raw_bytes.subspan(2);
        enc_data = lxb_encoding_data(LXB_ENCODING_UTF_16LE);
    } else if (raw_bytes.size() >= 2 && raw_bytes[0] == 0xFE && raw_bytes[1] == 0xFF) {
        raw_bytes = raw_bytes.subspan(2);
        enc_data = lxb_encoding_data(LXB_ENCODING_UTF_16BE);
    }

    // 2. HTTP Content-Type charset
    if (enc_data == nullptr && !header_charset.empty()) {
        enc_data = lxb_encoding_data_by_pre_name(
            reinterpret_cast<const lxb_char_t*>(header_charset.data()), header_charset.size());
    }

    // 3. HTML <meta charset=...> prescan
    if (enc_data == nullptr && scan_html_meta) {
        const std::string meta_cs = prescan_html_meta_charset(raw_bytes);
        if (!meta_cs.empty()) {
            enc_data = lxb_encoding_data_by_pre_name(
                reinterpret_cast<const lxb_char_t*>(meta_cs.data()), meta_cs.size());
        }
    }

    // 4. Fast-path: already valid UTF-8
    const std::string_view raw_sv(reinterpret_cast<const char*>(raw_bytes.data()), raw_bytes.size());
    if ((enc_data == nullptr || enc_data->encoding == LXB_ENCODING_UTF_8) && core::utf8::is_valid(raw_sv)) {
        result.utf8_text = std::string(raw_sv);
        result.detected_encoding = "UTF-8";
        return result;
    }

    // 5. Heuristic fallback for unlabeled non-UTF-8 pages (Shift_JIS -> EUC-JP -> Windows-1252)
    if (enc_data == nullptr) {
        if (looks_like_shift_jis(raw_bytes)) {
            enc_data = lxb_encoding_data(LXB_ENCODING_SHIFT_JIS);
        } else if (looks_like_euc_jp(raw_bytes)) {
            enc_data = lxb_encoding_data(LXB_ENCODING_EUC_JP);
        } else {
            enc_data = lxb_encoding_data(LXB_ENCODING_WINDOWS_1252);
        }
    }

    if (enc_data->encoding == LXB_ENCODING_UTF_8) {
        result.utf8_text = core::utf8::sanitize(raw_sv);
        result.detected_encoding = "UTF-8";
        result.warnings.push_back(IngestWarning::LossyReplacementOccurred);
        return result;
    }

    bool had_replacement = false;
    result.utf8_text = decode_with_lexbor(enc_data, raw_bytes, had_replacement);
    result.detected_encoding = std::string(reinterpret_cast<const char*>(enc_data->name));
    result.warnings.push_back(IngestWarning::NonUtf8Converted);
    if (had_replacement) {
        result.warnings.push_back(IngestWarning::LossyReplacementOccurred);
    }
    return result;
}

} // namespace xanadu::ingest
