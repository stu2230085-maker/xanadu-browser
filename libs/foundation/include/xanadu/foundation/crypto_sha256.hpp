#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace xanadu::foundation::crypto {

using Sha256Digest = std::array<std::uint8_t, 32>;

[[nodiscard]] Sha256Digest sha256(std::span<const std::uint8_t> data) noexcept;
[[nodiscard]] Sha256Digest sha256(std::string_view data) noexcept;

[[nodiscard]] Sha256Digest hmac_sha256(
    std::span<const std::uint8_t> key,
    std::span<const std::uint8_t> message) noexcept;

[[nodiscard]] Sha256Digest hmac_sha256(
    std::string_view key,
    std::span<const std::uint8_t> message) noexcept;

// Constant-time byte comparison to prevent timing side-channels (e.g. SAFECOOKIE SERVERHASH check).
[[nodiscard]] bool constant_time_equal(
    std::span<const std::uint8_t> a,
    std::span<const std::uint8_t> b) noexcept;

// OS CSPRNG (Windows BCryptGenRandom / Linux getrandom / /dev/urandom fallback).
[[nodiscard]] bool secure_random_bytes(std::span<std::uint8_t> out) noexcept;

[[nodiscard]] std::string to_hex_lower(std::span<const std::uint8_t> bytes);
[[nodiscard]] std::string to_hex_upper(std::span<const std::uint8_t> bytes);
[[nodiscard]] std::optional<std::vector<std::uint8_t>> from_hex(std::string_view hex);

} // namespace xanadu::foundation::crypto
