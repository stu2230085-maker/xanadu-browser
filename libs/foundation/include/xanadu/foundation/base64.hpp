#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace xanadu::foundation {

// Decodes standard RFC 4648 Base64 (ignoring ASCII whitespace/newlines).
[[nodiscard]] std::optional<std::vector<std::uint8_t>> base64_decode(std::string_view input);

// Encodes raw bytes to standard RFC 4648 Base64.
[[nodiscard]] std::string base64_encode(std::span<const std::uint8_t> bytes);

// Extracts and decodes the first X.509 PEM certificate block (-----BEGIN CERTIFICATE----- ... -----END CERTIFICATE-----)
// into raw DER bytes for SHA-256 TOFU fingerprinting.
[[nodiscard]] std::optional<std::vector<std::uint8_t>> extract_pem_certificate_der(std::string_view pem_text);

} // namespace xanadu::foundation
