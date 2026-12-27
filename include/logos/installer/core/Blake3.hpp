// logos/installer/core/Blake3.hpp — Portable BLAKE3-256 digest & hex/fingerprint helpers.
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace logos::installer::hash {

inline constexpr std::size_t kBlake3Bytes = 32;
using Digest32 = std::array<std::uint8_t, kBlake3Bytes>;

Digest32 blake3_256(std::span<const std::uint8_t> data);
Digest32 blake3_256(std::string_view text);

// Streams a file (`path` in UTF-8) in chunks and returns its BLAKE3-256 digest, or nullopt on I/O error.
std::optional<Digest32> blake3_256_file(const std::string& path);

std::string to_hex_lower(std::span<const std::uint8_t> bytes);
std::string to_hex_upper(std::span<const std::uint8_t> bytes);
std::optional<std::vector<std::uint8_t>> from_hex(std::string_view hex);

// Human-readable 64-bit fingerprint: first 8 bytes of BLAKE3-256(bytes) formatted as
// "7F3A 91C2 0B4D E8A6".
std::string fingerprint_64(std::span<const std::uint8_t> bytes);

}  // namespace logos::installer::hash
