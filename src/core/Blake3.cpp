#include <logos/installer/core/Blake3.hpp>

#include "blake3.h"

#include <filesystem>
#include <fstream>

namespace logos::installer::hash {

namespace {

int hexNibble(char c) noexcept {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

std::string toHex(std::span<const std::uint8_t> bytes, const char* digits) {
    std::string out;
    out.reserve(bytes.size() * 2);
    for (std::uint8_t b : bytes) {
        out.push_back(digits[b >> 4]);
        out.push_back(digits[b & 0x0f]);
    }
    return out;
}

}  // namespace

Digest32 blake3_256(std::span<const std::uint8_t> data) {
    blake3_hasher hasher;
    blake3_hasher_init(&hasher);
    if (!data.empty()) {
        blake3_hasher_update(&hasher, data.data(), data.size());
    }
    Digest32 out{};
    blake3_hasher_finalize(&hasher, out.data(), out.size());
    return out;
}

Digest32 blake3_256(std::string_view text) {
    return blake3_256(std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t*>(text.data()), text.size()));
}

std::optional<Digest32> blake3_256_file(const std::string& path) {
    std::ifstream ifs;
#if defined(_WIN32)
    // A narrow name would be read in the process's code page; `path` is UTF-8.
    try {
        ifs.open(std::filesystem::path(std::u8string(path.begin(), path.end())), std::ios::binary);
    } catch (const std::filesystem::filesystem_error&) {  // not UTF-8
        return std::nullopt;
    }
#else
    ifs.open(path, std::ios::binary);
#endif
    if (!ifs) return std::nullopt;
    blake3_hasher hasher;
    blake3_hasher_init(&hasher);
    std::array<char, 65536> buf{};
    while (ifs) {
        ifs.read(buf.data(), static_cast<std::streamsize>(buf.size()));
        const std::streamsize n = ifs.gcount();
        if (n > 0) {
            blake3_hasher_update(&hasher, buf.data(), static_cast<std::size_t>(n));
        }
    }
    if (ifs.bad()) return std::nullopt;
    Digest32 out{};
    blake3_hasher_finalize(&hasher, out.data(), out.size());
    return out;
}

std::string to_hex_lower(std::span<const std::uint8_t> bytes) {
    return toHex(bytes, "0123456789abcdef");
}

std::string to_hex_upper(std::span<const std::uint8_t> bytes) {
    return toHex(bytes, "0123456789ABCDEF");
}

std::optional<std::vector<std::uint8_t>> from_hex(std::string_view hex) {
    if (hex.size() >= 2 && hex[0] == '0' && (hex[1] == 'x' || hex[1] == 'X')) {
        hex.remove_prefix(2);
    }
    if ((hex.size() % 2) != 0) return std::nullopt;
    std::vector<std::uint8_t> out;
    out.reserve(hex.size() / 2);
    for (std::size_t i = 0; i < hex.size(); i += 2) {
        const int hi = hexNibble(hex[i]);
        const int lo = hexNibble(hex[i + 1]);
        if (hi < 0 || lo < 0) return std::nullopt;
        out.push_back(static_cast<std::uint8_t>((hi << 4) | lo));
    }
    return out;
}

std::string fingerprint_64(std::span<const std::uint8_t> bytes) {
    if (bytes.empty()) return {};
    const Digest32 d = blake3_256(bytes);
    const std::string hex = to_hex_upper(std::span<const std::uint8_t>(d.data(), 8));
    std::string out;
    out.reserve(19);
    for (std::size_t i = 0; i < hex.size(); i += 4) {
        if (!out.empty()) out.push_back(' ');
        out.append(hex.data() + i, 4);
    }
    return out;
}

}  // namespace logos::installer::hash
