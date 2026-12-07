#include <logos/installer/core/Semver.hpp>

#include <algorithm>
#include <cctype>
#include <charconv>

namespace logos::installer::semver {

namespace {

bool parseUint(std::string_view sv, std::uint64_t& out) {
    if (sv.empty()) return false;
    if (sv.size() > 1 && sv[0] == '0') return false;  // SemVer forbids leading zeros
    for (char c : sv) {
        if (c < '0' || c > '9') return false;
    }
    const auto [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), out);
    return ec == std::errc{} && ptr == sv.data() + sv.size();
}

bool isAllDigits(std::string_view sv) {
    if (sv.empty()) return false;
    for (char c : sv) {
        if (c < '0' || c > '9') return false;
    }
    return true;
}

int comparePrerelease(const std::vector<std::string>& a, const std::vector<std::string>& b) {
    if (a.empty() && b.empty()) return 0;
    if (a.empty()) return 1;   // Release > prerelease
    if (b.empty()) return -1;  // Prerelease < release

    const std::size_t n = std::min(a.size(), b.size());
    for (std::size_t i = 0; i < n; ++i) {
        if (a[i] == b[i]) continue;
        const bool a_num = isAllDigits(a[i]);
        const bool b_num = isAllDigits(b[i]);
        if (a_num && b_num) {
            std::uint64_t av = 0, bv = 0;
            std::from_chars(a[i].data(), a[i].data() + a[i].size(), av);
            std::from_chars(b[i].data(), b[i].data() + b[i].size(), bv);
            return av < bv ? -1 : 1;
        }
        if (a_num != b_num) {
            return a_num ? -1 : 1;  // Numeric identifiers have lower precedence than non-numeric
        }
        return a[i] < b[i] ? -1 : 1;
    }
    if (a.size() == b.size()) return 0;
    return a.size() < b.size() ? -1 : 1;
}

}  // namespace

std::optional<Version> parse(std::string_view text) {
    if (!text.empty() && (text.front() == 'v' || text.front() == 'V')) {
        text.remove_prefix(1);
    }
    if (text.empty()) return std::nullopt;

    Version out;
    // Strip optional +build metadata
    const std::size_t plus = text.find('+');
    if (plus != std::string_view::npos) {
        out.build = std::string(text.substr(plus + 1));
        if (out.build.empty()) return std::nullopt;
        text = text.substr(0, plus);
    }

    // Strip optional -prerelease
    std::string_view pre_sv;
    const std::size_t dash = text.find('-');
    if (dash != std::string_view::npos) {
        pre_sv = text.substr(dash + 1);
        if (pre_sv.empty()) return std::nullopt;
        text = text.substr(0, dash);
    }

    // Parse major.minor.patch
    const std::size_t dot1 = text.find('.');
    if (dot1 == std::string_view::npos) return std::nullopt;
    const std::size_t dot2 = text.find('.', dot1 + 1);
    if (dot2 == std::string_view::npos) return std::nullopt;
    if (text.find('.', dot2 + 1) != std::string_view::npos) return std::nullopt;

    if (!parseUint(text.substr(0, dot1), out.major)) return std::nullopt;
    if (!parseUint(text.substr(dot1 + 1, dot2 - dot1 - 1), out.minor)) return std::nullopt;
    if (!parseUint(text.substr(dot2 + 1), out.patch)) return std::nullopt;

    if (!pre_sv.empty()) {
        std::size_t start = 0;
        while (start <= pre_sv.size()) {
            const std::size_t dot = pre_sv.find('.', start);
            const std::string_view part = (dot == std::string_view::npos)
                ? pre_sv.substr(start)
                : pre_sv.substr(start, dot - start);
            if (part.empty()) return std::nullopt;
            if (isAllDigits(part) && part.size() > 1 && part[0] == '0') return std::nullopt;
            for (char c : part) {
                if (!std::isalnum(static_cast<unsigned char>(c)) && c != '-') {
                    return std::nullopt;
                }
            }
            out.prerelease.emplace_back(part);
            if (dot == std::string_view::npos) break;
            start = dot + 1;
        }
    }

    return out;
}

int compare(std::string_view a, std::string_view b) {
    const auto pa = parse(a);
    const auto pb = parse(b);
    if (!pa || !pb) {
        if (a == b) return 0;
        return a < b ? -1 : 1;
    }
    if (pa->major != pb->major) return pa->major < pb->major ? -1 : 1;
    if (pa->minor != pb->minor) return pa->minor < pb->minor ? -1 : 1;
    if (pa->patch != pb->patch) return pa->patch < pb->patch ? -1 : 1;
    return comparePrerelease(pa->prerelease, pb->prerelease);
}

}  // namespace logos::installer::semver
