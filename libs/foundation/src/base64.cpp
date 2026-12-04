#include <xanadu/foundation/base64.hpp>

#include <array>
#include <cctype>

namespace xanadu::foundation {

namespace {

constexpr char kEncodeTable[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

int decode_char(unsigned char c) noexcept {
    if (c >= 'A' && c <= 'Z') return static_cast<int>(c - 'A');
    if (c >= 'a' && c <= 'z') return static_cast<int>(c - 'a' + 26);
    if (c >= '0' && c <= '9') return static_cast<int>(c - '0' + 52);
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

} // namespace

std::optional<std::vector<std::uint8_t>> base64_decode(std::string_view input) {
    std::string clean;
    clean.reserve(input.size());
    for (char c : input) {
        if (std::isspace(static_cast<unsigned char>(c)) != 0) continue;
        clean.push_back(c);
    }
    if (clean.empty()) {
        return std::vector<std::uint8_t>{};
    }
    if ((clean.size() % 4) != 0) {
        return std::nullopt;
    }

    std::vector<std::uint8_t> out;
    out.reserve((clean.size() / 4) * 3);

    for (std::size_t i = 0; i < clean.size(); i += 4) {
        const char c0 = clean[i];
        const char c1 = clean[i + 1];
        const char c2 = clean[i + 2];
        const char c3 = clean[i + 3];

        const int v0 = decode_char(static_cast<unsigned char>(c0));
        const int v1 = decode_char(static_cast<unsigned char>(c1));
        if (v0 < 0 || v1 < 0) return std::nullopt;

        const bool pad2 = (c2 == '=');
        const bool pad3 = (c3 == '=');
        if (pad2 && !pad3) return std::nullopt;
        if ((pad2 || pad3) && (i + 4 < clean.size())) return std::nullopt;

        const int v2 = pad2 ? 0 : decode_char(static_cast<unsigned char>(c2));
        const int v3 = pad3 ? 0 : decode_char(static_cast<unsigned char>(c3));
        if (v2 < 0 || v3 < 0) return std::nullopt;

        const std::uint32_t triple =
            (static_cast<std::uint32_t>(v0) << 18) |
            (static_cast<std::uint32_t>(v1) << 12) |
            (static_cast<std::uint32_t>(v2) << 6) |
            static_cast<std::uint32_t>(v3);

        out.push_back(static_cast<std::uint8_t>((triple >> 16) & 0xFFU));
        if (!pad2) {
            out.push_back(static_cast<std::uint8_t>((triple >> 8) & 0xFFU));
        }
        if (!pad3) {
            out.push_back(static_cast<std::uint8_t>(triple & 0xFFU));
        }
    }
    return out;
}

std::string base64_encode(std::span<const std::uint8_t> bytes) {
    std::string out;
    out.reserve(((bytes.size() + 2) / 3) * 4);
    for (std::size_t i = 0; i < bytes.size(); i += 3) {
        const std::uint32_t b0 = bytes[i];
        const bool has1 = (i + 1 < bytes.size());
        const bool has2 = (i + 2 < bytes.size());
        const std::uint32_t b1 = has1 ? bytes[i + 1] : 0;
        const std::uint32_t b2 = has2 ? bytes[i + 2] : 0;

        const std::uint32_t triple = (b0 << 16) | (b1 << 8) | b2;
        out.push_back(kEncodeTable[(triple >> 18) & 0x3FU]);
        out.push_back(kEncodeTable[(triple >> 12) & 0x3FU]);
        out.push_back(has1 ? kEncodeTable[(triple >> 6) & 0x3FU] : '=');
        out.push_back(has2 ? kEncodeTable[triple & 0x3FU] : '=');
    }
    return out;
}

std::optional<std::vector<std::uint8_t>> extract_pem_certificate_der(std::string_view pem_text) {
    constexpr std::string_view kBegin = "-----BEGIN CERTIFICATE-----";
    constexpr std::string_view kEnd = "-----END CERTIFICATE-----";

    const auto start = pem_text.find(kBegin);
    if (start == std::string_view::npos) {
        return std::nullopt;
    }
    const std::size_t body_start = start + kBegin.size();
    const auto end = pem_text.find(kEnd, body_start);
    if (end == std::string_view::npos) {
        return std::nullopt;
    }
    auto der = base64_decode(pem_text.substr(body_start, end - body_start));
    if (!der || der->empty()) {
        return std::nullopt;
    }
    return der;
}

} // namespace xanadu::foundation
