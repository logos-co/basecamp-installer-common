// logos/installer/core/Semver.hpp — Self-contained SemVer 2.0.0 parser & comparator (Qt-free).
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace logos::installer::semver {

struct Version {
    std::uint64_t major = 0;
    std::uint64_t minor = 0;
    std::uint64_t patch = 0;
    std::vector<std::string> prerelease;
    std::string build;
};

// Parses strict SemVer 2.0.0 (optional leading 'v' ignored). Returns nullopt if invalid.
std::optional<Version> parse(std::string_view text);

// Returns -1 if a < b, 0 if a == b, +1 if a > b.
// Pre-release versions order strictly below their release; build metadata is ignored.
// If either string is not valid SemVer, falls back to lexicographical comparison.
int compare(std::string_view a, std::string_view b);

}  // namespace logos::installer::semver
